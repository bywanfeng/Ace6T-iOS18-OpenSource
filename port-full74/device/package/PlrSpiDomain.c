/* SPDX-License-Identifier: MIT
 * PLR110 QUP1 only. Reuse the qualified XNU USB translation code with
 * its own private table and bank. The USB stream itself is never edited.
 */
#include "PlrSpiDomain.h"
#include <GeniSpi.h>
#define QcomUsbDomainBuildTables PlrSpiBuildTables
#define QcomUsbDomainWriteAllowed PlrSpiWriteAllowed
#define QcomUsbDomainInstall PlrSpiInstall
#include "QcomUsbDmaDomain.h"
#undef QUSB_DOMAIN_IOVA
#undef QUSB_STREAM_ID
#undef QUSB_DOMAIN_DMA_BYTES
#define QUSB_DOMAIN_IOVA PLR_SPI_IOVA
#define QUSB_STREAM_ID 0xa3u
#define QUSB_DOMAIN_DMA_BYTES PLR_SPI_BYTES
_Static_assert(QUSB_DOMAIN_PT_BYTES == PLR_SPI_PT && PLR_SPI_BYTES == 8192, "SPI pages");
extern uintptr_t plr_spi_smmu_window(void);
extern void IODelay(unsigned int);
static uintptr_t window;
static QUSB_DOMAIN_LEASE lease;

static QUSB_DOMAIN_RESULT halted(const QUSB_DOMAIN_PLATFORM *p)
{
    volatile uint32_t *se=p->cookie;
    /* qcom-geni-se-common.h SE_DMA_DEBUG_REG0, TX/RX active. */
    if (!se || (se[SE_GENI_STATUS/4] & GENI_STATUS_M_ACTIVE) ||
        (se[0xe40/4] & 3u)) return QusbDomainCoreRunning;
    return QusbDomainOkay;
}
#include "PlrS4Domain.inc"

static void fence(void *cookie) { __asm__ volatile("dsb sy" ::: "memory"); }
static void pause_us(void *cookie,unsigned int us) { IODelay(us); }
static volatile void *reg_at(QUSB_U64 addr,unsigned width)
{
    if (!window || (addr&(width-1)) || addr<QUSB_SMMU_BASE ||
        addr-QUSB_SMMU_BASE>QUSB_SMMU_BYTES-width) return 0;
    return (volatile void *)(window+(addr-QUSB_SMMU_BASE));
}
static int rd32(void *cookie,QUSB_U64 addr,QUSB_U32 *out)
{
    volatile QUSB_U32 *reg=reg_at(addr,4);
    if (!out || !reg) return 0;
    *out=*reg;
    return 1;
}
static int rd64(void *cookie,QUSB_U64 addr,QUSB_U64 *out)
{
    volatile QUSB_U64 *reg=reg_at(addr,8);
    if (!out || !reg) return 0;
    *out=*reg;
    return 1;
}
static int writable(QUSB_U64 addr,QUSB_U64 value,unsigned width)
{
    QUSB_U32 cr;
    return PlrSpiWriteAllowed(&lease,addr,value,width) &&
        rd32(0,QUSB_SMMU_BASE,&cr) && !((cr^lease.original_cr0)&0x409u);
}
static int wr32(void *cookie,QUSB_U64 addr,QUSB_U32 val)
{
    volatile QUSB_U32 *reg=reg_at(addr,4);
    if (!reg || !writable(addr,val,4)) return 0;
    fence(0); *reg=val; fence(0);
    return 1;
}
static int wr64(void *cookie,QUSB_U64 addr,QUSB_U64 val)
{
    volatile QUSB_U64 *reg=reg_at(addr,8);
    if (!reg || !writable(addr,val,8)) return 0;
    fence(0); *reg=val; fence(0);
    return 1;
}
static int sync_tables(void *cookie,void *cpu,QUSB_U32 bytes)
{
    if (bytes!=PLR_SPI_PT || ((uintptr_t)cpu&4095u)) return 0;
    for (uintptr_t off=0;off<bytes;off+=64)
        __asm__ volatile("dc cvac, %0" :: "r"((uintptr_t)cpu+off) : "memory");
    fence(0);
    return 1;
}
int plr_spi_domain(volatile uint32_t *engine,void *arena,uint64_t pa,unsigned *stage)
{
    /* The single PLR110 touch worker runs after USB has published its
     * immutable route. The XNU profile has no other QUP1 users. */
    if (window || !engine || !stage || !(window=plr_spi_smmu_window())) return -1;
    QUSB_DOMAIN_PLATFORM p={(void *)engine,rd32,wr32,rd64,wr64,fence,pause_us,sync_tables};
    int rc=(int)PlrSpiInstall(&p,arena,pa,PLR_SPI_PT,pa+PLR_SPI_PT,PLR_SPI_BYTES,&lease);
    *stage=lease.stage;
    return rc;
}
int plr_spi_domain_live(void)
{
    QUSB_U32 v;
    return lease.active && lease.stage==LIVE &&
        rd32(0,lease.cb_base+0x58,&v) && fsr_a64(v) &&
        rd32(0,QUSB_SMMU_BASE+0x800+4*lease.index,&v) && v==lease.new_smr &&
        rd32(0,QUSB_SMMU_BASE+0xc00+4*lease.index,&v) && v==lease.new_s2cr;
}
