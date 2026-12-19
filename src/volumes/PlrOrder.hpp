// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "PlrLease.hpp"
#include "RootPublication.h" // upstream pure lifecycle and ancestry helpers only
namespace plrgroup {
enum Index:unsigned { OS=0, System=1, Data=2, Total=3 };
inline const uint8_t *identity(unsigned i){
    return i==OS?plr_OS.uuid:i==System?plr_SystemOS.uuid:i==Data?plrdata::expectedUUID:nullptr;
}
inline void format(const uint8_t *id,char (&out)[37]){
    const char digits[]="0123456789ABCDEF";
    unsigned n=0;
    for(unsigned i=0;i<16;i++){
        if(i==4||i==6||i==8||i==10)out[n++]='-';
        out[n++]=digits[id[i]>>4];out[n++]=digits[id[i]&15];
    }
    out[n]=0;
}
inline bool permission(unsigned i,bool known,bool writable){
    return i<Total && known && writable==(i==Data);
}
enum class Match { Absent, Unique, Ambiguous };
// All matches have already been filtered by UUID. Reject a second instance,
// provider mismatch, invalid iterator or vanished object.
template<class Cursor,class Window>
Match unique(Cursor &it,Window *window){
    auto *first=it.next();
    if(!it.valid())return Match::Ambiguous;
    if(!first)return Match::Absent;
    if(!it.under(first,window) || !it.valid() || it.next() || !it.valid())return Match::Ambiguous;
    return Match::Unique;
}
// One owner per lifetime. A partially published group remains claimed.
// Retry is safe only if nothing has been registered.
struct Gate {
    unsigned claim=0;
    bool acquire(){return !__atomic_exchange_n(&claim,1u,__ATOMIC_ACQ_REL);}
    void releaseEmpty(){__atomic_store_n(&claim,0u,__ATOMIC_RELEASE);}
};
template<class Ops> UfsRootPublicationResult run(Ops &ops) {
    UfsRootPlan plan{};
    const char *const names[]={"OS","SystemOS","Data"};
    if(!ufsBuildRootPlan(names,Total,plan) || plan.order[0]!=System ||
       plan.order[1]!=Data || plan.order[2]!=OS)return {UfsRootPhase::Identity,Total,0};
    auto result=ufsPrepareRootWindows(ops,Total);
    if(result.phase!=UfsRootPhase::Complete)return result;
    return ufsPublishRootWindows(ops,plan);
}
template<class Ops> bool ready(Ops &ops,unsigned i) {
    if(i!=System && ops.lookup(System)!=Match::Unique)return false;
    if(i==OS && ops.lookup(Data)!=Match::Unique)return false;
    return i==System || i==OS || i==Data;
}
// Check dependencies both before starting the service and before registration.
// A service started but not registered is stopped on a failed second check.
template<class Ops> bool activate(Ops &ops,unsigned i) {
    if(!ready(ops,i) || !ops.begin(i))return false;
    if(!ops.current(i) || !ready(ops,i)){
        ops.cancel(i);
        return false;
    }
    ops.announce(i);
    return true;
}
template<class Ops> bool confirm(Ops &ops,unsigned i) {
    for(unsigned tick=0;tick<=300;tick++){
        Match m=ops.lookup(i);
        if(m==Match::Ambiguous)return false;
        if(m==Match::Unique)return ready(ops,i);
        if(tick<300)ops.delay();
    }
    return false;
}
}
