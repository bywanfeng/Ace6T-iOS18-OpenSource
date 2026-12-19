// SPDX-License-Identifier: BSD-2-Clause-Patent
// QUP1 S4, 8-bit SPI mode 0, CS0. Descriptor layouts follow OnePlusOSS
// sm8845 2774f857, include/linux/msm_gpi.h and drivers/spi/spi-msm-geni.c.
#include "PlrGpi.hpp"
extern "C" {
#include <GeniSpi.h>
#include <S3910.h>
}
namespace plrgpi {
namespace {
enum : unsigned { Cold, Ready, Active, Failed, Opening, Closed };
// PLR110 C.11 reserved_regions and OnePlusOSS 2774f857. GPI descriptors
// (SID 0xb6) and QUP1 SE payloads (SID 0xa3) use separate IOVA spaces.
constexpr uint64_t ringFirst=0x100000ULL, ringEnd=0x200000ULL;
constexpr uint64_t dataFirst=0x40000000ULL, dataEnd=0x50000000ULL;
constexpr unsigned page=4096, ceiling=10000000;
bool ioPage(uint64_t a) {return a>=dataFirst && a<=dataEnd-page && !(a&(page-1));}
bool cpuPage(const void *p) {
    auto a=reinterpret_cast<uintptr_t>(p);
    return a && a<=UINTPTR_MAX-(page-1) && !(a&(page-1));
}
bool outside(const void *p,size_t n,const Channel &c) {
    if(!p)return true;
    auto a=reinterpret_cast<uintptr_t>(p);
    auto x=reinterpret_cast<uintptr_t>(c.tx),y=reinterpret_cast<uintptr_t>(c.rx);
    return a<=UINTPTR_MAX-(n-1) && (a+n-1<x || (a>=x && a-x>=page)) &&
           (a+n-1<y || (a>=y && a-y>=page));
}
int failed(Link &s) {
    if(plr_gpi_state(&s.queue)==PLR_GPI_READY && s.lane.held(s.lane.ctx,s.lane.generation))
        (void)plr_gpi_close(&s.queue);
    __atomic_store_n(&s.phase,Failed,__ATOMIC_RELEASE);
    s.lane.quarantine(s.lane.ctx);
    return GENI_ERR_IO;
}
}
bool configure(Link &s,const Channel &c,unsigned hz,unsigned select) {
    // Round upward so no divider can overspeed the S3910.
    auto div=(uint64_t(hz)+ceiling-1)/ceiling;
    if(!c.ctx || !c.held || !c.prepare || !c.complete || !c.quarantine ||
       !c.generation || !cpuPage(c.tx) || !cpuPage(c.rx) || c.tx==c.rx ||
       !ioPage(c.txIO) || !ioPage(c.rxIO) || c.txIO==c.rxIO ||
       c.setupCycles>255 || !div || div>0xfff || select>7)return false;
    const PlrGpiConfig &cfg=c.config;
    if(!plr_gpi_valid(&cfg) || cfg.chipSelect || cfg.owner!=c.ctx || cfg.buffer[0].iova!=c.txIO || cfg.buffer[1].iova!=c.rxIO ||
       cfg.buffer[0].bytes!=page || cfg.buffer[1].bytes!=page ||
       cfg.config0[0]!=0x03000004 || cfg.config0[1]!=(c.setupCycles<<8) ||
       cfg.config0[2]!=((select<<16)|uint32_t(div)))return false;
    for(unsigned i=0;i<3;i++) {
        auto n=cfg.ring[i].map.bytes;
        auto io=cfg.ring[i].map.iova;
        if(n!=(i==2?2048u:1024u) || io<ringFirst || io>ringEnd-n ||
           !outside(const_cast<const uint32_t *>(cfg.ring[i].words),n,c))return false;
    }
    unsigned expected=Cold;
    if(!__atomic_compare_exchange_n(&s.phase,&expected,Opening,false,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE))return false;
    s.lane=c;
    s.clock=(select<<16)|uint32_t(div);
    const auto result=mapAndArm(s);
    if(result!=Start::Armed || !c.held(c.ctx,c.generation) || plr_gpi_open(&s.queue,&cfg)!=0) {
        if(result==Start::Refused ||
           (plr_gpi_state(&s.queue)==PLR_GPI_DRAINED && unmapStopped(s)))
            __atomic_store_n(&s.phase,Closed,__ATOMIC_RELEASE);
        else (void)failed(s);
        return false;
    }
    __atomic_store_n(&s.phase,Ready,__ATOMIC_RELEASE);
    return true;
}
bool available(const Link &s) {
    unsigned p=__atomic_load_n(&s.phase,__ATOMIC_ACQUIRE);
    return p==Ready || p==Active;
}
bool drain(Link &s) {
    unsigned expected=Ready;
    if(!__atomic_compare_exchange_n(&s.phase,&expected,Active,false,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE))
        return expected==Closed || expected==Cold;
    if(!s.lane.held(s.lane.ctx,s.lane.generation) || plr_gpi_close(&s.queue)!=0 ||
       plr_gpi_state(&s.queue)!=PLR_GPI_DRAINED || !unmapStopped(s)) {
        (void)failed(s);
        return false;
    }
    __atomic_store_n(&s.phase,Closed,__ATOMIC_RELEASE);
    return true;
}
int packet(Link &s,const uint8_t *tx,uint8_t *rx,size_t n) {
    if(!n || n>S3910_PAYLOAD_MAX+7 || (!tx && !rx))return GENI_ERR_PARAM;
    unsigned expected=Ready;
    if(!__atomic_compare_exchange_n(&s.phase,&expected,Active,false,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE))
        return GENI_ERR_IO;
    const auto &c=s.lane;
    auto external=[&](const void *p) {
        auto a=reinterpret_cast<uintptr_t>(p);
        auto ring=reinterpret_cast<uintptr_t>(c.config.ring[0].words);
        return !p || (outside(p,n,c) && (a+n-1<ring || (a>=ring && a-ring>=page)));
    };
    if(!external(tx) || !external(rx)) {
        __atomic_store_n(&s.phase,Ready,__ATOMIC_RELEASE);
        return GENI_ERR_PARAM;
    }
    if(!c.held(c.ctx,c.generation))return failed(s);
    const unsigned len=unsigned(n),out=n>8?len:0,in=rx?len:0;
    // CONFIG0, GO and a single TX DMA element. The RX descriptor is
    // submitted before TX by exchange(). GO links the completion to RX.
    alignas(16) uint32_t send[12]={
        0x03000004u,c.setupCycles<<8,s.clock,0x00220001u,
        rx?3u:1u,0u,in,rx?0x00200801u:0x00200001u,
        0u,0u,len,out?0x00100200u:0x00110200u
    };
    alignas(16) uint32_t receive[4]={uint32_t(c.rxIO),uint32_t(c.rxIO>>32),in,0x00100000u};
    if(out) {
        send[8]=uint32_t(c.txIO);
        send[9]=uint32_t(c.txIO>>32);
        for(unsigned i=0;i<len;i++)c.tx[i]=tx?tx[i]:0xff;
    } else {
        for(unsigned i=0;i<len;i++)send[8+i/4]|=uint32_t(tx?tx[i]:0xff)<<(8*(i%4));
    }
    if(!c.prepare(c.ctx,out,in) || !c.held(c.ctx,c.generation))return failed(s);
    __atomic_thread_fence(__ATOMIC_RELEASE);
    if(plr_gpi_exchange(&s.queue,send,3,rx?receive:nullptr,rx?1:0,len)!=0)return failed(s);
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    if(!c.held(c.ctx,c.generation) || !c.complete(c.ctx,out,in) || !c.held(c.ctx,c.generation))
        return failed(s);
    for(unsigned i=0;i<in;i++)rx[i]=c.rx[i];
    __atomic_store_n(&s.phase,Ready,__ATOMIC_RELEASE);
    return 0;
}
}
