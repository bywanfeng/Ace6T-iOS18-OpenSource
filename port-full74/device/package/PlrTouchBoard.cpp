// SPDX-License-Identifier: BSD-2-Clause-Patent
// PLR110 C.11, adapted from UniXNU-ace6t-ios27 a92ee1d board/package/
// Ace6tPhysicalTouch.cpp. Reuse its power routines, clock and S3910 protocol.
// No writes to firmware trace areas. All allocations belong to this boot.
#include "PlrSpiProvider.hpp"
#include "PlrSpiDomain.h"
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IOLib.h>
#include <pexpert/pexpert.h>
#include "Ace6tTouchRpmh.h"
#include "PlrS3910Power.inc"

namespace {
uint32_t appsPin(uint32_t current,uint32_t mode) {
    // Alor TLMM bit 11 reports EGPIO support. Select APPS only when present.
    return (current&~0x3ffu) | mode | ((current&(1u<<11)) ? 1u<<12 : 0);
}
bool pinMode(TouchWindow &pin,unsigned mode) {
    uint32_t old=pin.base[0];
    if(old==UINT32_MAX)return false;
    TouchWindow::write(&pin,0,appsPin(old,mode));
    return (pin.base[0]&0x3ffu)==mode;
}
}

// A private IOService allows PlrSpiProvider to enforce a single open.
// The provider holds the controller's device memory and wrapper references.
class PlrTouchBoard final : public IOService {
    OSDeclareDefaultStructors(PlrTouchBoard)
    TouchWindow se,wrapper,irq,reset,gcc;
    IODeviceMemory *wrapMemory=nullptr;
    bool granted=false;
    bool powerUp(IOService *nub,unsigned *hz,unsigned *select) {
        if(granted || !nub || !hz || !select || strcmp(nub->getName(),"plr-touch"))return false;
        se.map=nub->mapDeviceMemoryWithIndex(0,kIOMapAnywhere | kIOMapInhibitCache);
        wrapper.map=wrapMemory->map(kIOMapAnywhere | kIOMapInhibitCache);
        if(!se.map || !wrapper.map)return false;
        se.base=reinterpret_cast<volatile uint32_t *>(se.map->getVirtualAddress());
        wrapper.base=reinterpret_cast<volatile uint32_t *>(wrapper.map->getVirtualAddress());
        if(!se.base || !wrapper.base || !gcc.open(0x100000,0x60000) ||
           !irq.open(0x0f137000,4096) || !reset.open(0x0f1a1000,4096))return false;
        peripheral_io clock={&gcc,TouchWindow::read,TouchWindow::write,TouchWindow::delay};
        int rc=sm8750_touch_clock(&clock,hz,select);
        if(rc || (gcc.base[SM8750_GCC_VOTE/4]&SM8750_GCC_VOTE_TOUCH)!=SM8750_GCC_VOTE_TOUCH){
            IOLog("PLR S3910 clock rc=%d\n",rc);
            return false;
        }
        uint32_t fw=se.base[GENI_FW_REVISION_RO/4];
        uint32_t state=se.base[SE_GENI_STATUS/4],dma=se.base[0xe40/4];
        IOLog("PLR SPI4 fw=%x status=%x dma=%x hz=%u sel=%u\n",fw,state,dma,*hz,*select);
        if(((fw>>GENI_FW_PROTO_SHIFT)&255)!=GENI_PROTO_SPI ||
           (state&GENI_STATUS_M_ACTIVE) || (dma&3u))return false;
        // Same-device pinctrl, mode 0. No global TLMM reset or PLL changes.
        TouchWindow pins[4];
        for(unsigned i=0;i<4;i++)if(!pins[i].open(0x0f130000+i*4096,4096))return false;
        for(unsigned i=0;i<4;i++)if(!pinMode(pins[i],((i==2?2u:1u)<<6)|4u))return false;
        volatile uint32_t trace[8]={};
        rc=ace6t_touch_avdd(trace);
        if(!rc){
            IOSleep(10);
            rc=ace6t_touch_power(trace);
        }
        IOLog("PLR S3910 rails stage=%x rc=%d\n",trace[1],rc);
        if(rc)return false;
        IOSleep(10);
        if(!pinMode(irq,(3u<<6)|3u))return false;
        TouchWindow::write(&reset,4,2);
        if(!pinMode(reset,(3u<<6)|(1u<<9)))return false;
        TouchWindow::write(&reset,4,0);
        IOSleep(10);
        TouchWindow::write(&reset,4,2);
        IOSleep(100);
        granted=(reset.base[1]&2u)!=0;
        return granted;
    }
    static bool begin(IOService *owner,IOService *nub,unsigned *hz,unsigned *select) {
        return static_cast<PlrTouchBoard *>(owner)->powerUp(nub,hz,select);
    }
    static bool asserted(IOService *owner) {
        auto *board=static_cast<PlrTouchBoard *>(owner);
        return board->granted && !(board->irq.base[1]&1u);
    }
    static void end(IOService *owner) {
        // No other driver uses QUP1 in this profile. Keep any live domain,
        // pages and rail votes in place until the hardware reset.
        static_cast<PlrTouchBoard *>(owner)->granted=false;
    }
public:
    bool describe(IOService *nub,plrhbp::Grant &g) {
        wrapMemory=IODeviceMemory::withRange(0xac0000,0x2000);
        if(!wrapMemory)return false;
        g.resources=this;
        g.engine=nub->getDeviceMemoryWithIndex(0);
        g.wrapper=wrapMemory;
        g.io={&se,TouchWindow::read,TouchWindow::write,TouchWindow::delay};
        g.wrapperRead={&wrapper,TouchWindow::read,nullptr,nullptr};
        g.begin=begin;g.asserted=asserted;g.end=end;
        return true;
    }
    void free() override {
        OSSafeReleaseNULL(wrapMemory);
        IOService::free();
    }
};
OSDefineMetaClassAndStructors(PlrTouchBoard,IOService)

bool plrhbp::copyBoardGrant(IOService *nub,Grant &out) {
    unsigned enabled=0;
    if(!PE_parse_boot_argn("plr-spi4",&enabled,sizeof(enabled)) || enabled!=1)return false;
    auto *board=new PlrTouchBoard;
    if(board && board->init() && board->describe(nub,out))return true;
    OSSafeReleaseNULL(board);
    return false;
}
bool plrhbp::isBoard(IOService *owner) {
    return OSDynamicCast(PlrTouchBoard,owner)!=nullptr;
}
bool plrhbp::setupBoardDma(geni_spi &spi) {
    // One 12 KiB page table plus 4 KiB each for TX and RX. Pin the entire
    // allocation for the boot after any attempt to install the new route.
    static IOBufferMemoryDescriptor *pinned;
    constexpr size_t bytes=PLR_SPI_PT+PLR_SPI_BYTES;
    if(pinned || !spi.se.ctx || !spi.info.qup_hw_version)return false;
    auto *buf=IOBufferMemoryDescriptor::inTaskWithOptions(kernel_task,
        IOOptionBits(kIODirectionInOut)|IOOptionBits(kIOMemoryPhysicallyContiguous)|
        IOOptionBits(kIOMemoryMapperNone),bytes,4096);
    if(!buf)return false;
    IOByteCount span=0;
    auto pa=buf->getPhysicalSegment(0,&span,kIOMemoryMapperNone);
    auto *cpu=static_cast<uint8_t *>(buf->getBytesNoCopy());
    if(!pa || !cpu || span<bytes || ((pa|uintptr_t(cpu))&4095u) || pa>UINT64_MAX-bytes) {
        buf->release();
        return false;
    }
    pinned=buf;
    memset(cpu,0,bytes);
    auto *tx=cpu+PLR_SPI_PT;
    cleanInval(nullptr,tx,PLR_SPI_BYTES);
    unsigned stage=0;
    int rc=plr_spi_domain(static_cast<TouchWindow *>(spi.se.ctx)->base,cpu,pa,&stage);
    IOLog("PLR SPI4 domain rc=%d stage=%u sid=a3\n",rc,stage);
    if(rc || !plr_spi_domain_live())return false;
    spi.use_dma=1;
    spi.poll_only=2;
    spi.dma={nullptr,clean,cleanInval,inval,tx,tx+4096,PLR_SPI_IOVA,PLR_SPI_IOVA+4096,4096};
    return true;
}
