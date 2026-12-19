// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <mach/mach.h>
#include <mach/mach_vm.h>
#include "PlrLease.hpp"
#ifdef PLR_TEST_FIRMWARE
#include "Replay.hpp"
#endif
namespace plrgroup {
#include "Relative.inc"
inline void hostAccess(const plrstage::Span &s,bool immutable) {
    auto addr=mach_vm_address_t(s.p);
    vm_prot_t prot=immutable?VM_PROT_READ:(VM_PROT_READ|VM_PROT_WRITE);
    if(immutable)assert(mach_vm_protect(mach_task_self(),addr,s.capacity,TRUE,prot)==KERN_SUCCESS);
    const auto finish=addr+s.capacity;
    while(addr<finish){
        mach_port_t object=MACH_PORT_NULL;
        mach_vm_size_t length=0;
        auto start=addr;
        vm_region_basic_info_data_64_t info{};
        mach_msg_type_number_t count=VM_REGION_BASIC_INFO_COUNT_64;
        auto rc=mach_vm_region(mach_task_self(),&start,&length,VM_REGION_BASIC_INFO_64,
                   reinterpret_cast<vm_region_info_t>(&info),&count,&object);
        if(MACH_PORT_VALID(object))assert(mach_port_deallocate(mach_task_self(),object)==KERN_SUCCESS);
        assert(rc==KERN_SUCCESS && count==VM_REGION_BASIC_INFO_COUNT_64);
        assert(start<=addr && start+length>addr && info.protection==prot && !info.shared);
        if(immutable)assert(info.max_protection==VM_PROT_READ);
        addr=start+length;
    }
}
inline void testScratch(const plr_volatile_input &s,const vr_crypto &crypto) {
    using Status=plrdata::Status;
    plrdata::Disk<Slab> disk;
    std::mutex lock; Page page={},first={},changed={}; bool online=true;
    const uint64_t at=211125;
    auto io=[&](bool output) {
        unsigned count=0;
        auto cb=[&](Status status,uint64_t n){assert(status==Status::Ok && n==4096);++count;};
        assert(disk.submit(lock,online,page,!output,output,at,8,4096,cb)==Status::Ok && count==1);
    };
    assert(disk.open(s,crypto)==Status::Ok && disk.snapshot().poolBytes==pool);
    assert(disk.matches(plrdata::expectedUUID));
    io(false);first=page;
    for(auto &c:page.data)c^=0x53;
    changed=page;io(true);page={};io(false);assert(!memcmp(page.data,changed.data,4096));
    auto used=disk.snapshot().usedBytes;
    assert(used>=plrdata::nonzero*plrdata::page && used<=plrdata::nonzero*plrdata::page+8192);
    disk.close();
    for(size_t i=0;i<used;i++)assert(!s.pieces[0].p[i]);
    for(size_t i=0;i<s.table.n;i++)assert(!s.table.p[i]);
    assert(disk.open(s,crypto)==Status::Ok);io(false);assert(!memcmp(page.data,first.data,4096));
    disk.close();assert(!Slab::live);
}
inline void regroup(Span *spans,Storage &storage,const vr_crypto &crypto
#ifdef PLR_TEST_FIRMWARE
    ,File *files
#endif
){
    Inventory v{};
    v.reserved=v.mapped=slots()+2;
    assert(v.mapped==sizeof(model)/sizeof(*model));
    v.reservationEpoch=v.mappingEpoch=22;v.xnu=modelWindow;
    Span more[]={allocate(table),allocate(pool)};
    for(unsigned i=0;i<v.mapped;i++){
        bool ro=i<slots();
        auto &s=ro?spans[i]:more[i-slots()];
#ifndef PLR_TEST_FIRMWARE
        hostAccess(s,ro);
#endif
        assert(s.capacity==model[i].bytes);
        v.regions[v.reserved-1-i]={model[i],22,ro?Use::Immutable:Use::Scratch,i};
        v.maps[i]={model[i],s.p,ro?read:read|write,0,0,i};
    }
#ifdef PLR_TEST_FIRMWARE
    replay::run(v,files,crypto);
    for(unsigned i=0;i<v.mapped;i++)hostAccess(i<slots()?spans[i]:more[i-slots()],i<slots());
#endif
    Inputs out{};
    assert(derive(v,out)==Error::OK);
    auto same=[](plr_span a,plr_span b){assert(a.p==b.p && a.n==b.n);};
    same(storage.seed,out.roots.seed);
    for(int i=0;i<2;i++){
        auto &a=i?storage.os:storage.system;
        auto &b=i?out.roots.os:out.roots.system;
        same(a.index,b.index);same(a.proof,b.proof);
        assert(a.pieces==b.pieces);
        for(unsigned j=0;j<a.pieces;j++)same(a.data[j],b.data[j]);
    }
    storage=out.roots; // Both real plr_open calls below now use the derived views.
    testScratch(out.data,crypto);
    for(auto &s:more)assert(!munmap(s.p,s.capacity));
    printf("{\"host_readonly_and_max_readonly\":%u,\"synthetic_reservations\":%u,\"scratch_reopened\":true,\"scratch_table_and_used_bytes_zeroed\":true,\"pool_mib\":256}\n",slots(),v.mapped);
}
}
