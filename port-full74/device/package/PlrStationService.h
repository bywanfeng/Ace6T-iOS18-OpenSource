// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
// Run inside the pinned registrar's SCPreferences lock. A dictionary has
// no order. Never attach an arbitrary old location's service to this set.
static bool plr_dict(CFTypeRef v) {return v && CFGetTypeID(v)==CFDictionaryGetTypeID();}
static bool plr_string(CFTypeRef v) {return v && CFGetTypeID(v)==CFStringGetTypeID() && CFStringGetLength(v)>0;}

// SystemConfiguration's DHCPInfoGetLeaseExpirationTime is NULL for an
// infinite lease. Apple publishes LeaseStartTime in that case. Do not
// promote a malformed/partially read finite lease to an infinite one.
static inline int plr_lease_status(CFDictionaryRef info, CFDateRef end) {
    if (!plr_dict(info)) return -1;
    const CFAbsoluteTime now=CFAbsoluteTimeGetCurrent();
    CFDateRef start=CFDictionaryGetValue(info,CFSTR("LeaseStartTime"));
    if (start && (CFGetTypeID(start)!=CFDateGetTypeID() ||
                  !(CFDateGetAbsoluteTime(start)>0 && CFDateGetAbsoluteTime(start)<=now)))
        return -1;
    if (end) {
        if (CFGetTypeID(end)!=CFDateGetTypeID()) return -1;
        CFAbsoluteTime expiry=CFDateGetAbsoluteTime(end);
        if (!(expiry>0) || (start && !(expiry>CFDateGetAbsoluteTime(start)))) return -1;
        return expiry>now;
    }
    if (!start || CFDictionaryContainsKey(info,CFSTR("LeaseExpirationTime"))) return -1;
    CFDataRef duration=CFDictionaryGetValue(info,CFSTR("Option_51"));
    if (duration && (CFGetTypeID(duration)!=CFDataGetTypeID() ||
                     CFDataGetLength(duration)!=4 ||
                     memcmp(CFDataGetBytePtr(duration),"\xff\xff\xff\xff",4))) return -1;
    return 1;
}
static bool plr_member(CFDictionaryRef entry, CFStringRef device) {
    if (!plr_dict(entry)) return false;
    CFDictionaryRef i=CFDictionaryGetValue(entry,CFSTR("Interface"));
    if (!plr_dict(i)) return false;
    CFStringRef name=CFDictionaryGetValue(i,CFSTR("DeviceName"));
    return plr_string(name) && CFEqual(name,device);
}
struct PlrSelect {
    CFTypeRef (*current)(CFTypeRef);
    CFArrayRef (*members)(CFTypeRef);
    CFStringRef (*id)(CFTypeRef);
    Boolean (*enabled)(CFTypeRef);
    CFArrayRef (*order)(CFTypeRef);
};
static int plr_choose(const struct PlrSelect *fn, CFTypeRef prefs, CFDictionaryRef all,
                      CFStringRef device, CFStringRef *out) {
    *out=NULL;
    if (!plr_dict(all) || !plr_string(device)) return EINVAL;
    CFIndex count=CFDictionaryGetCount(all);
    if (!count) return 0;
    if (count>4096) return E2BIG;
    const void **keys=calloc((size_t)count,sizeof(*keys));
    if (!keys) return ENOMEM;
    CFDictionaryGetKeysAndValues(all,keys,NULL);
    unsigned candidates=0;
    for (CFIndex i=0;i<count;++i)
        if (plr_member(CFDictionaryGetValue(all,keys[i]),device)) ++candidates;
    free(keys);
    if (!candidates) return 0;
    if (!fn->current || !fn->members || !fn->id || !fn->enabled || !fn->order) return ENOSYS;
    CFTypeRef active=fn->current(prefs);
    if (!active) return ENOENT;
    CFArrayRef members=fn->members(active);
    CFArrayRef order=fn->order(active); // borrowed
    CFStringRef winner=NULL;
    CFIndex best=0;
    bool ambiguous=false;
    if (members && CFGetTypeID(members)==CFArrayGetTypeID() &&
        (!order || CFGetTypeID(order)==CFArrayGetTypeID())) {
        CFIndex size=order?CFArrayGetCount(order):0;
        for (CFIndex k=0;k<CFArrayGetCount(members);++k) {
            CFTypeRef item=CFArrayGetValueAtIndex(members,k);
            CFStringRef key=fn->id(item);
            if (!plr_string(key) || !plr_member(CFDictionaryGetValue(all,key),device) ||
                !fn->enabled(item)) continue;
            CFIndex rank=size;
            if (size) {
                CFIndex pos=CFArrayGetFirstIndexOfValue(order,CFRangeMake(0,size),key);
                if (pos!=kCFNotFound) rank=pos;
            }
            if (!winner || rank<best) { winner=key; best=rank; ambiguous=false; }
            else if (rank==best && !CFEqual(key,winner)) ambiguous=true;
        }
    }
    if (winner && !ambiguous) *out=CFRetain(winner);
    if (members) CFRelease(members);
    CFRelease(active);
    return *out?0:EBUSY;
}

// The serialized station worker may have committed a newly created service
// before configd accepted its apply notification. Keep only that transaction
// in memory. An existing service never starts a repair on its own.
struct PlrPendingApply {
    CFStringRef serviceID, setID;
    CFDictionaryRef entry;
    bool missing, spent;
};
static void plr_forget_apply(struct PlrPendingApply *p) {
    if (p->serviceID) CFRelease(p->serviceID);
    if (p->setID) CFRelease(p->setID);
    if (p->entry) CFRelease(p->entry);
    *p=(struct PlrPendingApply){0};
}
static inline void plr_remember_apply(struct PlrPendingApply *p,CFStringRef id,CFStringRef setID,
                               CFDictionaryRef all,CFStringRef device) {
    plr_forget_apply(p);
    if (!plr_string(id) || !plr_string(setID) || !plr_dict(all)) return;
    CFDictionaryRef entry=CFDictionaryGetValue(all,id);
    if (!plr_member(entry,device)) return;
    p->serviceID=CFStringCreateCopy(NULL,id);
    p->setID=CFStringCreateCopy(NULL,setID);
    p->entry=CFPropertyListCreateDeepCopy(NULL,entry,kCFPropertyListImmutable);
    if (!p->serviceID || !p->setID || !p->entry) plr_forget_apply(p);
}
struct PlrApplyAPI {
    CFPropertyListRef (*copy)(CFTypeRef,CFStringRef);
    int (*error)(void);
    Boolean (*apply)(CFTypeRef);
};
// Called under the preferences lock, only after plr_choose has resolved
// the current enabled member and the registrar has confirmed membership.
static inline int plr_finish_apply(struct PlrPendingApply *p,const struct PlrApplyAPI *api,
                            CFTypeRef prefs,CFStringRef id,CFStringRef setID,
                            CFDictionaryRef all,CFStringRef device) {
    if (!p->serviceID) return 0;
    CFDictionaryRef entry=plr_dict(all)?CFDictionaryGetValue(all,id):NULL;
    if (!plr_string(setID) || !CFEqual(p->setID,setID) || !CFEqual(p->serviceID,id) ||
        !plr_member(entry,device) || !CFEqual(entry,p->entry)) {
        plr_forget_apply(p);
        return 0; // the registration now belongs to a different configuration
    }
    CFStringRef key=CFStringCreateWithFormat(NULL,NULL,CFSTR("Setup:/Network/Service/%@/Interface"),id);
    CFPropertyListRef setup=key && api->copy?api->copy(NULL,key):NULL;
    int error=!setup && key && api->copy?api->error():0;
    if (key) CFRelease(key);
    if (setup) {
        CFTypeRef name=plr_dict(setup)?CFDictionaryGetValue(setup,CFSTR("DeviceName")):NULL;
        bool visible=plr_string(name) && CFEqual(name,device);
        CFRelease(setup);
        if (visible) { plr_forget_apply(p); return 0; }
    }
    // An indeterminate read or a failed second notification disables further
    // writes. Later visibility may still confirm setup. A retry never commits.
    if (error!=1004) p->spent=true;
    if (p->spent) return EIO;
    if (!p->missing) { p->missing=true; return EAGAIN; }
    p->spent=true;
    if (!api->apply(prefs)) return EIO;
    plr_forget_apply(p);
    return 0;
}
