# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Adapt the pinned PLR110 SC helper in a temporary include only."""
import hashlib

def adapt_registration(data:bytes) -> str:
    if hashlib.sha256(data).hexdigest() != '14d2e6ee4b8794893247acc8ea69e8619915496139c5c14b56a901fd0afea6c9':
        raise ValueError('Unexpected Ace6tWifiConfig.c input')
    src=data.decode().split('int main(void) {')[0]
    src=src.replace('static int configure_system_wifi(', '#include "PlrStationService.h"\nstatic int configure_system_wifi(')
    src=src.replace('char service_id[128]) {','char service_id[128], CFStringRef station_name) {')
    src=src.replace('CFSTR("en0")','station_name').replace('SCPreferencesLock(prefs,true)','SCPreferencesLock(prefs,false)')
    src=src.replace('#undef SC_FN','''    SC_FN(Boolean,SCNetworkServiceGetEnabled,(CFTypeRef));
    SC_FN(CFStringRef,SCNetworkSetGetSetID,(CFTypeRef));
    SC_FN(CFPropertyListRef,SCDynamicStoreCopyValue,(CFTypeRef,CFStringRef));
    SC_FN(CFArrayRef,SCNetworkSetGetServiceOrder,(CFTypeRef));
#undef SC_FN
    static struct PlrPendingApply pending;
    service_id[0]=0;''')
    src=src.replace('    CFMutableDictionaryRef services=', '''    if (!old && SCError()!=1004) { SCPreferencesUnlock(prefs); CFRelease(prefs); return EIO; }
    if (old && !plr_dict(old)) { SCPreferencesUnlock(prefs); CFRelease(prefs); return EINVAL; }
    CFMutableDictionaryRef services=''')
    a=src.index('    CFIndex count=CFDictionaryGetCount(services);')
    b=src.index('    if(!service){',a)
    src=src[:a]+'''    const struct PlrSelect fn={SCNetworkSetCopyCurrent,SCNetworkSetCopyServices,
        SCNetworkServiceGetServiceID,SCNetworkServiceGetEnabled,SCNetworkSetGetServiceOrder};
    result=plr_choose(&fn,prefs,services,station_name,&service);
    if(result) {
        plr_forget_apply(&pending);
        if(services)CFRelease(services);
        SCPreferencesUnlock(prefs);
        CFRelease(prefs);
        return result;
    }
    const bool created=!service;
    if (created) plr_forget_apply(&pending);
''' +src[b:]
    # Rechecking an existing service must not recreate a location or bind
    # the service elsewhere after an inconsistent SC read.
    src=src.replace('    if(!result&&!set){', '''    if(!result&&!set&&!created)result=ENOENT;
    if(!result&&!set){''')
    src=src.replace('        if(!present){', '''        if(!present&&!created)result=ENOENT;
        else if(!present){''')
    src=src.replace('    if(!result&&changed&&!SCPreferencesApplyChanges(prefs))result=EIO;',
                    '''    if (!result && changed && !SCPreferencesApplyChanges(prefs)) {
        if (created && SCNetworkSetGetSetID)
            plr_remember_apply(&pending,service,SCNetworkSetGetSetID(set),
                               SCPreferencesGetValue(prefs,CFSTR("NetworkServices")),station_name);
        result=EIO;
    } else if (!result && !changed && pending.serviceID) {
        const struct PlrApplyAPI api={SCDynamicStoreCopyValue,SCError,SCPreferencesApplyChanges};
        result=plr_finish_apply(&pending,&api,prefs,service,
            SCNetworkSetGetSetID?SCNetworkSetGetSetID(set):NULL,services,station_name);
    } else if (result) plr_forget_apply(&pending);''')
    src=src.replace('    CFStringGetCString(service,service_id,128,kCFStringEncodingUTF8);',
                    '''    if (!result && !CFStringGetCString(service,service_id,128,kCFStringEncodingUTF8)) {
        service_id[0]=0; result=EINVAL;
    }''')
    # Same dlopen object is already pinned for the lifetime of the worker.
    src=src.replace('    void *sc=dlopen(', '    static void *sc;\n    if (!sc) sc=dlopen(')
    return src
