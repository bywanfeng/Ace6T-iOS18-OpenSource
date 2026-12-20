// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <stdint.h>
#include <string.h>
#include "NativeAdrenoABI.h"

namespace plrgpu {
// Fixed diagnostic categories only. A task name never leaves this lookup.
enum Role : unsigned { Other, Compositor, Shell, Icon, Settings, CameraService, RoleCount };
enum Stage : unsigned { Open, Query, CreateQueue, Submit, WaitFence, OtherFailure, StageCount };
inline const char *label(Role r) {
    switch (r) {
    case Compositor:return "backboardd";
    case Shell:return "SpringBoard";
    case Icon:return "iconservicesagent";
    case Settings:return "Preferences";
    case CameraService:return "cameracaptured";
    default:return "other";
    }
}
inline Role classify(const char *name) {
    for (unsigned i=1;i<RoleCount;i++)
        if (!strcmp(name,label(Role(i)))) return Role(i);
    return Other;
}
inline Stage stage(uint32_t method) {
    switch (method) {
    case NativeAdrenoMethodQuery:return Query;
    case NativeAdrenoMethodCreateQueue:return CreateQueue;
    case NativeAdrenoMethodSubmit:return Submit;
    case NativeAdrenoMethodWaitFence:return WaitFence;
    default:return OtherFailure;
    }
}
// Immutable wire layout of the existing Turnip role-only diagnostic.
// Routine submissions and the optional file trace do not depend on it.
constexpr uint32_t threadMethod=0x7102;
struct ThreadRecord {
    uint64_t sequence,us;
    uint32_t event,pid;
    uint64_t value[12];
};
static_assert(sizeof(ThreadRecord)==120 && __builtin_offsetof(ThreadRecord,value)==24);
inline bool validThread(const ThreadRecord &r, Role role) {
    if (role!=Compositor || r.event!=63 || !r.value[0] || r.value[1]<1 || r.value[1]>3 ||
        r.sequence || r.us || r.pid) return false;
    for (unsigned i=2;i<12;++i) if (r.value[i]) return false;
    return true;
}
struct Totals { uint32_t ok, failed, timeout; };
class Observer {
    Totals counts[RoleCount][StageCount]{};
public:
    // Counts are per opening role and stage, including timeouts. A successful
    // Submit has passed runtime_submit and advanced that connection's fence.
    bool record(Role r,Stage s,bool ok,bool timeout,Totals &out) {
        if (r>=RoleCount || s>=StageCount || (s==OtherFailure && ok)) return false;
        auto &c=counts[r][s];
        auto *value=ok?&c.ok:(timeout?&c.timeout:&c.failed);
        uint32_t n=__atomic_add_fetch(value,1u,__ATOMIC_RELAXED);
        if (!n || (n>2 && (n&(n-1)) && (n&16383u))) return false;
        out={__atomic_load_n(&c.ok,__ATOMIC_RELAXED),__atomic_load_n(&c.failed,__ATOMIC_RELAXED),
             __atomic_load_n(&c.timeout,__ATOMIC_RELAXED)};
        return true;
    }
};
}

namespace plrgpu {
// Separate budgets per role and operation. Do not take the client lock from
// the observer. A serial number is local to this boot and identifies a single
// IOKit connection, so fence counters cannot be compared across connections.
struct Interval {
    uint64_t start, acquired, end, hidAt;
    unsigned hid;
    uint64_t wait() const { return acquired - start; }
    uint64_t run() const { return end - acquired; }
    bool active() const { return hid && hidAt && hidAt <= start && start - hidAt <= 2000000; }
};
class TraceLimit {
    uint64_t last[RoleCount][2][4]{};
public:
    bool take(Role r,Stage s,Interval &i,bool error,unsigned &reason) {
        if (r==Other || r>=RoleCount || (s!=Submit && s!=WaitFence) ||
            !i.start || i.acquired<i.start || i.end<i.acquired) return false;
        if (!i.active()) { i.hid=0; i.hidAt=0; }
        reason=error?3u:((i.wait()>=2000 || i.end-i.start>=8000)?2u:(i.hid?1u:0u));
        const uint64_t interval[4]={30000000,500000,250000,1000000};
        uint64_t *p=&last[r][s==WaitFence][reason];
        uint64_t old=__atomic_load_n(p,__ATOMIC_RELAXED);
        if (old && (old>=i.end || i.end-old<interval[reason])) return false;
        return __atomic_compare_exchange_n(p,&old,i.end,false,__ATOMIC_RELAXED,__ATOMIC_RELAXED);
    }
};
}
