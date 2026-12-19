"""Build the PLR110 controller port from the board and DMA sources already pinned here."""
from plr_build import *

def build_spi_board(a, ace):
    # Ace6tTouchDma also contains a physical-address transport and a second
    # HID scheduler. Keep only the board rails, MMIO and cache maintenance.
    path=ace/'Ace6tTouchDma.cpp'
    assert sha(path)=='abdad430f69fa590f8436c55bc49a93cd5bcb3471b42ad46d224dc0df12af7fd'
    upstream=path.read_text()
    window=upstream[upstream.index('struct TouchWindow {'):upstream.index('static void checkpoint(')]
    window=window.replace('struct TouchWindow {','struct TouchWindow {\n    ~TouchWindow() { OSSafeReleaseNULL(map); }')
    power=upstream[upstream.index('extern "C" int ace6t_touch_power(',upstream.index('static void touchPoll(')):
                   upstream.index('extern "C" int ace6t_touch_dma_probe(')]
    power=power.replace('extern "C" int ace6t_touch_', 'static int ace6t_touch_')
    assert power.count('static int ace6t_touch_')==2 and 'configureUfsSmmu' not in power
    (a.out/'PlrS3910Power.inc').write_text('// SPDX-License-Identifier: BSD-2-Clause-Patent\n'
        +window+'static void checkpoint(volatile uint32_t *trace,uint32_t step){ trace[1]=step; }\n'+power)
    # Use the same translated SMMUv2 implementation as the XNU console.
    # Keep its conflict checks, ASID selection, local sync and write policy.
    soc=a.out/'QcomXnuUsbDebug/soc'
    src=soc/'QcomUsbDmaDomain.c'
    assert sha(src)=='f0dc5112f3b4ec215adefd907b0261816f3f7a37c105f8cb09eb721586e4c07a'
    code=src.read_text()
    code=code[:code.index('static QUSB_DOMAIN_RESULT halted(')]+code[code.index('static QUSB_DOMAIN_RESULT write_value('):]
    code=code[:code.index('QUSB_DOMAIN_RESULT QcomUsbDomainRestore(')]
    old='for(i=0;i<8;i++) p[1024+i]=(dma+4096ULL*i)|LEAF_FLAGS;'
    assert code.count(old)==1
    code=code.replace(old,'''/* TX is device read-only. RX is device read/write. Both are NX. */
  for(i=0;i<2;i++) p[1024+i]=(dma+4096ULL*i)|LEAF_FLAGS|(i==0?0x80U:0U);''')
    code=code.replace('exactly eight RW/NX/nG pages','two NX/nG pages').replace('SID40','the QUP1 SID')
    assert 'QUSB_DWC3_BASE' not in code and 'r=halted(p)' in code
    (a.out/'PlrS4Domain.inc').write_text(code)
    a.compile(kit/'PlrSpiDomain.c',['-DQUD_SOC_HEADER="PlrUsbSoc.h"','-I'+str(soc)])
    a.compile(kit/'PlrTouchBoard.cpp')
