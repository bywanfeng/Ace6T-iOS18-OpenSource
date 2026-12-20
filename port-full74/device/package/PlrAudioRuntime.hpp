// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <mach/vm_param.h>
#include "PlrAudioControl.hpp"
#include "PlrAdspTransport.hpp"
#if defined(KERNEL) && defined(__arm64__)
#include "PlrTfaBoard.hpp"
#endif

extern "C" boolean_t pmap_valid_page(ppnum_t);
extern "C" int plr_audio_request_intent(QcomGlink *, QcomGlinkChannel *);

namespace plraudio {
static unsigned reserved;
static PlrAudioLease bootLease;
static adsp::Transport transport;
static Playback playback;
static Program program;
static Intent intent;
static unsigned lastPhase, lastDsp;

static bool outsideVm(uint64_t at, unsigned bytes) {
    for (unsigned i=0;i<bytes;i+=4096)
        if (pmap_valid_page(static_cast<ppnum_t>((at+i)>>PAGE_SHIFT))) return false;
    return true;
}
static void progress(QcomGlink &link, unsigned need, unsigned packets, unsigned records, uint64_t now, bool lost) {
    if (lost || !need || link.broken || transport.state==adsp::Transport::FileError) {
        intent.close();
        program.fail();
    } else if (program.phase==Program::Building) {
        if (program.seal(packets,records) && __atomic_load_n(&reserved,__ATOMIC_ACQUIRE))
            intent.begin(link,now);
    }
    const bool negotiating=transport.state<=adsp::Transport::NoOwner;
    if (program.phase==Program::Staged && negotiating)
        intent.poll(link,now,plr_audio_request_intent);
    if (negotiating && lastPhase!=intent.phase) {
        lastPhase=intent.phase;
        IOLog("PLR aintent v1 state=%u asked=%u ack=%u commands=%u staged=%u rpc_data=0 graph_sent=0 play=0\n",
              lastPhase,intent.sent,intent.peer ? unsigned(intent.peer->intent_reply) : 0,
              program.count,unsigned(program.phase==Program::Staged));
    }
    if (transport.state==adsp::Transport::Off) return;
    const bool valid=__atomic_load_n(&reserved,__ATOMIC_ACQUIRE)!=0;
#if defined(KERNEL) && defined(__arm64__)
    if (valid && !lost && !link.broken && program.phase==Program::Staged &&
        transport.state==adsp::Transport::Online && playback.phase==Playback::Armed) {
        if (!tfa::plr_tfa_join(&playback,&bootLease)) lost=true;
        // Cold setup may consume more than one poll period.
        now=transport.clock();
    }
#endif
    transport.tick(link,intent,program,playback,bootLease,now,
                   lost || !valid || program.phase==Program::Failed);
    if (lastDsp!=transport.state) {
        lastDsp=transport.state;
        IOLog("PLR adspctl v1 state=%u modules=%u rpc=%u rpc_tx=%u rx_calls=%u amdb=%u amdb_tx=%u rpc_error=%u amdb_error=%u playback=%u\n",
              lastDsp,transport.libraries.valid,unsigned(transport.rpc.phase),transport.rpc.sent,
              transport.rpc.reverse,unsigned(transport.amdb.step),transport.amdb.sent,
              transport.rpc.failure,transport.amdb.result,unsigned(playback.phase));
    }
}
}

// Called once after the independently checked PlrLifetime and boot receipt.
// The XNU VM inventory is checked without mapping or reading reserved memory.
extern "C" void plr_audio_boot(uint64_t epoch, uint64_t key, uint64_t xnu, uint64_t bytes,
                               uint64_t rx, uint64_t tx, const uint64_t *starts,
                               const uint64_t *sizes, unsigned count) {
    DTEntry node=nullptr;
    unsigned size=0;
    const void *p=nullptr;
    PlrAudioLease r{};
    const bool present=SecureDTLookupEntry(nullptr,"/chosen",&node)==kSuccess &&
        SecureDTGetProperty(node,PLR_AUDIO_PROPERTY,&p,&size)==kSuccess && p && size==sizeof(r);
    if (present) __builtin_memcpy(&r,p,sizeof(r));
    const bool bound=present && SecureDTLookupEntry(nullptr,"/chosen/memory-map",&node)==kSuccess &&
        SecureDTGetProperty(node,"AudioPdHeap",&p,&size)==kSuccess && plrAudioBound(&r,epoch,key,p,size);
    const bool disjoint=bound && plrAudioDisjoint(&r,xnu,bytes,rx,tx,starts,sizes,count);
    const bool outside=disjoint && plraudio::outsideVm(r.heap,r.heapBytes) &&
                                  plraudio::outsideVm(r.pool,r.poolBytes);
    // Single boot producer. Publish the immutable lease with release ordering.
    plraudio::bootLease=outside?r:PlrAudioLease{};
#if defined(KERNEL) && defined(__arm64__)
    plraudio::domain::plr_adsp_dma_boot(outside ? &plraudio::bootLease : nullptr);
    if (outside && !plraudio::domain::plr_adsp_dma_matches(&plraudio::bootLease)) return;
#endif
    __atomic_store_n(&plraudio::reserved,unsigned(outside),__ATOMIC_RELEASE);
    IOLog("PLR areserve v1 present=%u raw=%u final=%u flags=%u bound=%u disjoint=%u outside=%u assign=0 dma=0\n",
          unsigned(present),r.rawCount,r.finalCount,r.flags,unsigned(bound),unsigned(disjoint),unsigned(outside));
}
