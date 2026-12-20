// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <stdint.h>

namespace plrdisplay {
// These are software retirements. A panel latch or a causal link between
// individual HID events and presented images cannot be inferred from them.
enum PaceKind : unsigned { AllFrames, DragFrames, PresentWork, GpuCall, PanelStores, BeforePost, PaceKinds };
struct PaceValues {
    unsigned total=0, bins[8]{};
    uint64_t sum=0, peak=0;
};
struct PaceSeries {
    // One writer per series. The regular worker takes a bounded snapshot.
    unsigned revision=0;
    PaceValues v{};
    static unsigned bucket(bool frame,uint64_t x) {
        if(frame)return x<8334?0:x<11112?1:x<16667?2:x<20001?3:x<33334?4:x<50001?5:x<100001?6:7;
        return x<500?0:x<1000?1:x<1500?2:x<2000?3:x<3000?4:x<4000?5:x<8000?6:7;
    }
    void add(bool frame,uint64_t elapsed) {
        if(__atomic_load_n(&v.total,__ATOMIC_RELAXED)==UINT32_MAX ||
           elapsed>UINT64_MAX-__atomic_load_n(&v.sum,__ATOMIC_RELAXED))return;
        __atomic_add_fetch(&revision,1u,__ATOMIC_SEQ_CST);
        __atomic_add_fetch(&v.total,1u,__ATOMIC_RELAXED);
        __atomic_add_fetch(&v.bins[bucket(frame,elapsed)],1u,__ATOMIC_RELAXED);
        __atomic_add_fetch(&v.sum,elapsed,__ATOMIC_RELAXED);
        if(elapsed>__atomic_load_n(&v.peak,__ATOMIC_RELAXED))
            __atomic_store_n(&v.peak,elapsed,__ATOMIC_RELAXED);
        __atomic_add_fetch(&revision,1u,__ATOMIC_SEQ_CST);
    }
    bool read(PaceValues &out) const {
        const unsigned stamp=__atomic_load_n(&revision,__ATOMIC_SEQ_CST);
        if(stamp&1u)return false;
        out.total=__atomic_load_n(&v.total,__ATOMIC_RELAXED);
        for(unsigned i=0;i<8;++i)out.bins[i]=__atomic_load_n(&v.bins[i],__ATOMIC_RELAXED);
        out.sum=__atomic_load_n(&v.sum,__ATOMIC_RELAXED);
        out.peak=__atomic_load_n(&v.peak,__ATOMIC_RELAXED);
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
        return stamp==__atomic_load_n(&revision,__ATOMIC_SEQ_CST);
    }
};
struct Cadence {
    PaceSeries metric[PaceKinds]{};
    unsigned lastFrame=0, lastContact=0;
    uint64_t lastTime=0;
    void retire(unsigned frame,uint64_t valid,uint64_t start,uint64_t now,
                unsigned contact,unsigned phase,uint64_t input) {
        if(!frame || !valid || start<valid || now<start || (lastTime && now<=lastTime))return;
        // A move must be recent at BOTH boundaries and from the same gesture.
        // A long delay remains visible if motion continued during the stall.
        const unsigned active=(phase==2 && input && input<=now && now-input<=34000)?contact:0;
        if(lastFrame && frame==lastFrame+1u) {
            metric[AllFrames].add(true,now-lastTime);
            if(active && lastContact==active)metric[DragFrames].add(true,now-lastTime);
        }
        metric[BeforePost].add(false,start-valid);
        lastTime=now;
        lastFrame=frame;
        lastContact=active;
    }
    void scaled(bool burst,unsigned elapsed,unsigned gpu,unsigned store) {
        metric[PresentWork].add(false,elapsed);
        metric[GpuCall].add(false,gpu);
        if(burst)metric[PanelStores].add(false,store);
    }
};
} // namespace plrdisplay
