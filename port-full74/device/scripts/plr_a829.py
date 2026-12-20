"""Assemble the PLR110 Gen8.9 backend from the pinned v65 board, in isolation."""
from plr_build import *
import shutil

def section(src,start,end,body=''):
    i=src.index(start)
    return src[:i]+body+src[src.index(end,i):]

def replace_once(src,old,new):
    assert src.count(old)==1, f'missing or ambiguous snippet: {old[:80]!r}'
    return src.replace(old,new)

def upgrade_runtime_12slot(src):
    src=replace_once(src,
        'extern "C" void pmap_set_cache_attributes(ppnum_t, unsigned int);',
        'extern "C" void pmap_set_cache_attributes(ppnum_t, unsigned int);\nextern "C" void delay_for_interval(uint32_t interval, uint32_t scale_factor);')
    src=replace_once(src,
        '{0x60401000, 0x01000, false, nullptr, nullptr, 0}, // GMU render context queue',
        '{0x60401000, 0x0c000, false, nullptr, nullptr, 0}, // GMU render context queues (12 x 4 KiB slots)')
    src=replace_once(src,
        'uint32_t runtimeContext = 1;\nAce6tA829TableArena *runtimeRetiredArena;',
        '''constexpr unsigned kGmuCtxSlots = 12u;
struct GmuCtxSlot {
    uint32_t context;
    uint32_t timestamp;
    uint64_t tablePhysical;
    uint64_t lastUse;
    Ace6tA829TableArena *arena;
    Ace6tA829TableArena *retiredArena;
};
uint32_t runtimeContext = 0;
uint64_t runtimeCtxUseSeq = 0;
unsigned runtimeLastSlot = kGmuCtxSlots;
GmuCtxSlot gmuCtxSlots[kGmuCtxSlots]{};''')
    src=replace_once(src,
        'void cpState(volatile uint32_t *record) {\n    const uint32_t offsets[] = {0x815, 0x12, 0x806, 0x807, 0x8b5, 0x06a};\n    for (unsigned i = 0; i < 6; ++i) {\n        cpDiagnostic(record, 1, 0x51 + i);\n        cpDiagnostic(record, 26 + i, cp_registers[offsets[i]]);\n    }',
        'void cpState(volatile uint32_t *record) {\n    if (cp_registers) {\n        const uint32_t offsets[] = {0x815, 0x12, 0x806, 0x807, 0x8b5, 0x06a};\n        for (unsigned i = 0; i < 6; ++i) {\n            cpDiagnostic(record, 1, 0x51 + i);\n            cpDiagnostic(record, 26 + i, cp_registers[offsets[i]]);\n        }\n    }')
    src=replace_once(src,
        '        if (tag == 0x4a555047) cpDiagnostic(record, 1, 0x47);\n        gpuDelay(10);',
        '        if (tag == 0x4a555047) cpDiagnostic(record, 1, 0x47);\n        if (i < 30u || !runtimeGate) gpuDelay(10); else delay_for_interval(100, 1000);')
    src=replace_once(src,
        'extern "C" int ace6t_a829_hfi_bw_table(',
        '''static void drainHfiMessages() {
    uint32_t *table = reinterpret_cast<uint32_t *>(regions[6].cpu);
    uint32_t *mh = table + 18;
    __asm__ volatile("dc ivac, %0\\n dsb sy" : :
                     "r"(reinterpret_cast<uintptr_t>(mh) & ~uintptr_t(63)) : "memory");
    const uint32_t read = mh[10], write = mh[11];
    if (read != write && read < 1024 && write < 1024) {
        mh[10] = write;
        clean(mh, 48);
    }
}

extern "C" int ace6t_a829_hfi_bw_table(''')
    src=replace_once(src,
        '''static int registerDrawContext(volatile uint32_t *record, volatile uint32_t *gmu,
                               uint32_t context = 1, uint64_t root = 0) {
    Region &queue = regions[22];
    auto *header = reinterpret_cast<uint32_t *>(queue.cpu);
    constexpr unsigned headerWords = 12;
    header[1] = queue.iova + headerWords * sizeof(uint32_t);
    header[2] = queue.bytes / sizeof(uint32_t) - headerWords;
    clean(header, headerWords * sizeof(uint32_t));

    constexpr uint32_t notify = 1u << 5;
    constexpr uint32_t flags = notify | 0x10u | 0x2u | 0x40u;
    const uint64_t ttbr = (root ? root : drawSpace.root) | (2ull << 48);
    uint32_t reg[] = {(18u << 20) | (7u << 8) | 128u, context, flags,
                      uint32_t(ttbr), uint32_t(ttbr >> 32), context, 0};
    int status = hfi_request(record, gmu, reg, 7, 0x43555047);
    cpDiagnostic(record, 63, 1);
    cpDiagnostic(record, 64, status);
    if (status) return status;

    uint32_t pointers[] = {(19u << 20) | (11u << 8) | 134u, context,
        0x40400080, 0, 0x40400084, 0, 0, 0, 1, queue.iova, 0};
    status = hfi_request(record, gmu, pointers, 11, 0x43555047);
    cpDiagnostic(record, 63, 2);
    cpDiagnostic(record, 64, status);
    return status;
}

static int submitContextDraw(volatile uint32_t *record, volatile uint32_t *gmu,
                             const Ace6tA829Ib *ibs, unsigned count, uint32_t timestamp,
                             uint32_t context = 1) {
    auto *header = reinterpret_cast<volatile uint32_t *>(regions[22].cpu);
    unsigned next = 0;
    const int status = ace6t_a829_queue_stage(header, regions[22].bytes / 4 - 12,
                                             context, timestamp, ibs, count, &next);''',
        '''static int registerDrawContext(volatile uint32_t *record, volatile uint32_t *gmu,
                               uint32_t context = 1, uint64_t root = 0, unsigned slot = 0) {
    constexpr unsigned kSlotBytes = 0x1000u;
    Region &queue = regions[22];
    const uint32_t slotOff = slot * kSlotBytes;
    const uint32_t qIova = queue.iova + slotOff;
    auto *header = reinterpret_cast<uint32_t *>(queue.cpu + slotOff);
    constexpr unsigned headerWords = 12;
    header[1] = qIova + headerWords * sizeof(uint32_t);
    header[2] = kSlotBytes / sizeof(uint32_t) - headerWords;
    clean(header, headerWords * sizeof(uint32_t));

    constexpr uint32_t notify = 1u << 5;
    constexpr uint32_t flags = notify | 0x10u | 0x2u | 0x40u;
    const uint64_t asid = 2ull + slot;
    const uint64_t ttbr = (root ? root : drawSpace.root) | (asid << 48);
    uint32_t reg[] = {(18u << 20) | (7u << 8) | 128u, context, flags,
                      uint32_t(ttbr), uint32_t(ttbr >> 32), static_cast<uint32_t>(asid), 0};
    int status = hfi_request(record, gmu, reg, 7, 0x43555047);
    cpDiagnostic(record, 63, 1);
    cpDiagnostic(record, 64, status);
    if (status) return status;

    const uint32_t startAddr  = 0x40400080u + slot * 0x40u;
    const uint32_t retireAddr = 0x40400084u + slot * 0x40u;
    uint32_t pointers[] = {(19u << 20) | (11u << 8) | 134u, context,
        startAddr, 0, retireAddr, 0, 0, 0, 1, qIova, 0};
    status = hfi_request(record, gmu, pointers, 11, 0x43555047);
    cpDiagnostic(record, 63, 2);
    cpDiagnostic(record, 64, status);
    return status;
}

static int submitContextDraw(volatile uint32_t *record, volatile uint32_t *gmu,
                             const Ace6tA829Ib *ibs, unsigned count, uint32_t timestamp,
                             uint32_t context = 1, unsigned slot = 0) {
    constexpr unsigned kSlotBytes = 0x1000u;
    auto *header = reinterpret_cast<volatile uint32_t *>(regions[22].cpu + slot * kSlotBytes);
    unsigned next = 0;
    const int status = ace6t_a829_queue_stage(header, kSlotBytes / 4 - 12,
                                             context, timestamp, ibs, count, &next);''')
    src=replace_once(src,
        '        pmap_set_cache_attributes(ppnum_t(regions[22].physical >> 12), VM_WIMG_USE_DEFAULT);',
        '        for (unsigned offset = 0; offset < regions[22].bytes; offset += 4096)\n            pmap_set_cache_attributes(ppnum_t((regions[22].physical + offset) >> 12), VM_WIMG_USE_DEFAULT);')
    src=replace_once(src,
        '    pmap_set_cache_attributes(ppnum_t(regions[22].physical >> 12), VM_WIMG_WCOMB);',
        '    for (unsigned offset = 0; offset < regions[22].bytes; offset += 4096)\n        pmap_set_cache_attributes(ppnum_t((regions[22].physical + offset) >> 12), VM_WIMG_WCOMB);')
    src=replace_once(src,
        'extern "C" bool ace6t_a829_runtime_ready(void) {',
        '''extern "C" IOReturn ace6t_a829_runtime_timestamp(uint64_t *ticks) {
    if (!ticks) return kIOReturnBadArgument;
    *ticks = 0;
    if (!runtimeGmu) return kIOReturnNotReady;
    volatile uint32_t *gmu = reinterpret_cast<volatile uint32_t *>(runtimeGmu->getVirtualAddress());
    constexpr uint32_t lowIdx = 0x1f840u - 0x37000u / 4u;
    constexpr uint32_t highIdx = 0x1f841u - 0x37000u / 4u;
    for (unsigned attempt = 0; attempt < 8; ++attempt) {
        const uint32_t hi1 = gmu[highIdx];
        const uint32_t lo = gmu[lowIdx];
        const uint32_t hi2 = gmu[highIdx];
        if (hi1 == hi2) {
            *ticks = (uint64_t(hi1) << 32) | lo;
            return kIOReturnSuccess;
        }
    }
    return kIOReturnTimeout;
}

extern "C" void ace6t_a829_runtime_error_text(uint32_t wordOffset, const uint32_t *words, uint32_t count) {
    if (!words || !count || count > 32) return;
    IOLog("ACE6T_GPU err off=%u w0=%x count=%u\\n", wordOffset, words[0], count);
}

extern "C" bool ace6t_a829_runtime_ready(void) {''')
    src=replace_once(src,
        '''    bool registered = false, madeCurrent = false;
    // A context was unregistered after the previous completed submission.
    // Alternate two IDs so switch-away has finished before reusing an ID.
    // Growing the firmware's ID namespace per batch eventually refuses a
    // REGISTER_CONTEXT even though prior work has retired.
    uint32_t context = 2u + (runtimeContext++ & 1u), timestamp = 0;
    if (arena && !status) {
        times[1] = mach_absolute_time();
        if (!status) {
            status = buffers->synchronize(true);
            times[2] = mach_absolute_time();
        }
        if (!status) {
            const uint64_t tlbBegan = mach_absolute_time();
            gpu_context[0x610 / 4] = 2;
            gpu_context[0x7f0 / 4] = 1;
            __asm__ volatile("dsb sy" ::: "memory");
            unsigned spins = 0;
            while ((gpu_context[0x7f4 / 4] & 1) && ++spins < 10000) gpuDelay(1);
            if (spins == 10000) status = kIOReturnTimeout;
            costs[5] = mach_absolute_time()-tlbBegan;
        }
        if (!status) {
            bzero(regions[22].cpu, regions[22].bytes);
            registered = true; // failed acknowledgement may still mean firmware accepted it
            if (registerDrawContext(runtimeRecord, gmu, context, tablePhysical))
                status = kIOReturnIOError;
            times[3] = mach_absolute_time();
        }
        auto *end = reinterpret_cast<volatile uint32_t *>(regions[21].cpu + 0x84);
        for (unsigned at = 0; !status && at < count;) {
            unsigned batch = count - at;
            if (batch > 82) batch = 82;
            ++timestamp;
            *end = 0; clean(const_cast<uint32_t *>(end), sizeof(*end));
            if (submitContextDraw(runtimeRecord, gmu, ibs + at, batch, timestamp, context))
                status = kIOReturnIOError;
            else madeCurrent=true;
            unsigned spins = 0;
            while (!status && ++spins < 50000) {
                __asm__ volatile("dc ivac, %0\\n dsb sy" :: "r"(end) : "memory");
                if (*end == timestamp) break;
                gpuDelay(10);
            }
            if (!status && *end != timestamp) status = kIOReturnTimeout;
            at += batch;
        }
        times[4] = mach_absolute_time();
        if (!status && registered) {
            uint32_t unregister[] = {(22u << 20) | (3u << 8) | 129u, context, timestamp};
            if (hfi_request(runtimeRecord, gmu, unregister, 3, 0x43555047))
                status = kIOReturnIOError;
            else registered = false;
        }
        times[5] = mach_absolute_time();
        if (registered) { runtimeLost = true; *lost = true; }
        if (!status) status = buffers->synchronize(false);
        times[6] = mach_absolute_time();
    }
    // A failed completion leaves the arena pinned, as firmware may still
    // refer to it. The device restart reclaims that state.
    if (arena && !registered) {
        // A completed context can remain current on the CP until the next
        // context switch runs its switch-away amble. Its page tables must
        // survive that switch, even after UNREGISTER_CONTEXT is acknowledged.
        if (madeCurrent) {
            if (runtimeRetiredArena != arena) {
                if (runtimeRetiredArena) runtimeRetiredArena->release();
                runtimeRetiredArena = arena;
            } else {
                arena->release();
            }
        } else {
            arena->release();
        }
    }''',
        '''    uint32_t context = 0, timestamp = 0;
    if (arena && !status) {
        times[1] = mach_absolute_time();
        if (!status) {
            status = buffers->synchronize(true);
            times[2] = mach_absolute_time();
        }
        constexpr unsigned kSlotBytes = 0x1000u;
        const unsigned qcap = kSlotBytes / sizeof(uint32_t) - 12u;
        const unsigned maxBatches = (count + 81u) / 82u;
        const unsigned neededWords = maxBatches * 12u + count * 3u + 16u;
        unsigned slot = kGmuCtxSlots;
        bool reuse = false;
        for (unsigned i = 0; i < kGmuCtxSlots; ++i) {
            if (gmuCtxSlots[i].context != 0 && gmuCtxSlots[i].arena == arena &&
                gmuCtxSlots[i].tablePhysical == tablePhysical) {
                slot = i;
                if (gmuCtxSlots[i].timestamp < 0x7fff0000u) {
                    auto *qhdr = reinterpret_cast<volatile uint32_t *>(regions[22].cpu + i * kSlotBytes);
                    const unsigned qread = qhdr[5], qwrite = qhdr[6];
                    const unsigned usedWords = (qcap + qwrite - qread) % qcap;
                    if (qread < qcap && qwrite < qcap && usedWords + neededWords < qcap) reuse = true;
                }
                break;
            }
        }
        if (slot == kGmuCtxSlots) {
            for (unsigned i = 0; i < kGmuCtxSlots; ++i) {
                if (gmuCtxSlots[i].context == 0) { slot = i; break; }
            }
            if (slot == kGmuCtxSlots) {
                slot = 0u;
                for (unsigned i = 1; i < kGmuCtxSlots; ++i) {
                    if (gmuCtxSlots[i].lastUse < gmuCtxSlots[slot].lastUse) slot = i;
                }
            }
        }
        GmuCtxSlot &cs = gmuCtxSlots[slot];
        auto *end = reinterpret_cast<volatile uint32_t *>(regions[21].cpu + 0x84u + slot * 0x40u);
        const uint32_t slotAsid = 2u + slot;
        const uint64_t ctxPhaseBegan = mach_absolute_time();
        if (!status && !reuse) {
            if (cs.context != 0) {
                uint32_t unregister[] = {(22u << 20) | (3u << 8) | 129u, cs.context, cs.timestamp};
                if (hfi_request(runtimeRecord, gmu, unregister, 3, 0x43555047)) {
                    status = kIOReturnIOError;
                    runtimeLost = true;
                    *lost = true;
                } else {
                    if (cs.retiredArena != cs.arena) {
                        if (cs.retiredArena) cs.retiredArena->release();
                        cs.retiredArena = cs.arena;
                    } else if (cs.arena) {
                        cs.arena->release();
                    }
                    cs.context = 0; cs.tablePhysical = 0; cs.timestamp = 0; cs.arena = nullptr;
                }
            }
            if (!status) {
                const uint64_t tlbBegan = mach_absolute_time();
                gpu_context[0x610 / 4] = slotAsid;
                gpu_context[0x7f0 / 4] = 1;
                __asm__ volatile("dsb sy" ::: "memory");
                unsigned spins = 0;
                while ((gpu_context[0x7f4 / 4] & 1) && ++spins < 10000) gpuDelay(1);
                if (spins == 10000) status = kIOReturnTimeout;
                costs[5] = mach_absolute_time() - tlbBegan;
            }
            if (!status) {
                uint32_t cand = 2u;
                for (unsigned tries = 0; tries < 60u; ++tries) {
                    cand = 2u + (runtimeContext++ % 60u);
                    bool inUse = false;
                    for (unsigned i = 0; i < kGmuCtxSlots; ++i)
                        if (gmuCtxSlots[i].context == cand) { inUse = true; break; }
                    if (!inUse) break;
                }
                context = cand;
                auto *q64 = reinterpret_cast<volatile uint64_t *>(regions[22].cpu + slot * kSlotBytes);
                for (size_t i = 0; i < kSlotBytes / sizeof(uint64_t); ++i) q64[i] = 0;
                *end = 0;
                clean(const_cast<uint32_t *>(end), sizeof(*end));
                if (registerDrawContext(runtimeRecord, gmu, context, tablePhysical, slot)) {
                    status = kIOReturnIOError;
                    runtimeLost = true;
                    *lost = true;
                    arena = nullptr;
                } else {
                    cs.context = context; cs.tablePhysical = tablePhysical;
                    cs.timestamp = 0; cs.lastUse = ++runtimeCtxUseSeq;
                    cs.arena = arena; arena = nullptr;
                }
            }
        } else if (!status) {
            cs.lastUse = ++runtimeCtxUseSeq;
            if (tableChanged) {
                const uint64_t tlbBegan = mach_absolute_time();
                gpu_context[0x610 / 4] = slotAsid;
                gpu_context[0x7f0 / 4] = 1;
                __asm__ volatile("dsb sy" ::: "memory");
                unsigned spins = 0;
                while ((gpu_context[0x7f4 / 4] & 1) && ++spins < 10000) gpuDelay(1);
                if (spins == 10000) status = kIOReturnTimeout;
                costs[5] = mach_absolute_time() - tlbBegan;
            }
        }
        if (!status) runtimeLastSlot = slot;
        times[3] = mach_absolute_time();
        costs[6] = times[3] >= ctxPhaseBegan + costs[5] ? times[3] - ctxPhaseBegan - costs[5] : 0;
        uint64_t freq = 0;
        __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(freq));
        const uint64_t timeoutTicks = freq ? (freq / 2u) : 9600000ull;
        for (unsigned at = 0; !status && at < count;) {
            unsigned batch = count - at;
            if (batch > 82) batch = 82;
            ++cs.timestamp;
            timestamp = cs.timestamp;
            context = cs.context;
            if (submitContextDraw(runtimeRecord, gmu, ibs + at, batch, timestamp, context, slot))
                status = kIOReturnIOError;
            const uint64_t waitBegan = mach_absolute_time();
            unsigned spins = 0;
            while (!status) {
                __asm__ volatile("dc ivac, %0\\n dsb sy" :: "r"(end) : "memory");
                if (*end == timestamp) break;
                if (mach_absolute_time() - waitBegan >= timeoutTicks) {
                    status = kIOReturnTimeout;
                    break;
                }
                if (++spins <= 120) gpuDelay(5);
                else if (spins <= 180) gpuDelay(10);
                else delay_for_interval(20, 1000);
            }
            if (!status && *end != timestamp) status = kIOReturnTimeout;
            at += batch;
        }
        times[4] = mach_absolute_time();
        if (!status) drainHfiMessages();
        times[5] = mach_absolute_time();
        if (status && cs.context != 0) { runtimeLost = true; *lost = true; }
        if (!status) status = buffers->synchronize(false);
        times[6] = mach_absolute_time();
    }
    if (arena) arena->release();''')
    src=replace_once(src,
        '    costs[6] = times[3]>=times[2]+costs[5] ? times[3]-times[2]-costs[5] : 0;\n',
        '')
    src=replace_once(src,
        '        // Three 4 KiB queues follow the 848-byte table. The unused tail of the\n        // 16 KiB allocation carries host diagnostics after a failed submission.\n        auto *fault = reinterpret_cast<uint32_t *>(regions[6].cpu + 0x3e00);\n        bzero(fault, 256);',
        '        if (cp_registers && regions[6].cpu) {\n        auto *fault = reinterpret_cast<uint32_t *>(regions[6].cpu + 0x3e00);\n        for (size_t i = 0; i < 256 / sizeof(uint32_t); ++i)\n            reinterpret_cast<volatile uint32_t *>(fault)[i] = 0;')
    src=replace_once(src,
        '        cp_registers[0x81c] = 0;\n        __asm__ volatile("dsb sy" ::: "memory");\n    }',
        '        cp_registers[0x81c] = 0;\n        __asm__ volatile("dsb sy" ::: "memory");\n        }\n    }')
    src=replace_once(src,
        '    if (status || runtimeContext <= 3)\n        IOLog("ACE6T_GPU submit ctx=%u ibs=%u ts=%u status=%x lost=%u\\n",',
        '    if (status || *lost || runtimeCosts.submits <= 3)\n        IOLog("ACE6T_GPU submit ctx=%u ibs=%u ts=%u status=%x lost=%u\\n",')
    return src

def prepare_client_segments(src):
    # The submitter owns its BO list from map through synchronous completion.
    # The global lock still serializes all SMMU, GMU and fence operations.
    src=replace_once(src,'    IOLockLock(runtimeGate);','''    const IOReturn prepared = buffers->preparePendingSegments();
    const uint64_t preparedAt = mach_absolute_time();
    IOLockLock(runtimeGate);''')
    src=replace_once(src,'    uint64_t costs[11] = {times[0]-entered};',
                     '    uint64_t costs[11] = {times[0]-preparedAt, preparedAt-entered};')
    src=replace_once(src,'    IOReturn status = buffers->syncTables(runtimeGlobals,',
                     '    IOReturn status = prepared ? prepared : buffers->syncTables(runtimeGlobals,')
    src=replace_once(src,'    if (tableChanged) ++runtimeCosts.tableBuilds; else ++runtimeCosts.tableHits;',
                     '''    if (!status && arena) {
        if (tableChanged) ++runtimeCosts.tableBuilds; else ++runtimeCosts.tableHits;
    }''')
    src=replace_once(src,'    costs[9] = times[7]>=times[6] ? times[7]-times[6] : 0;',
                     '    costs[9] = times[6] && times[7]>=times[6] ? times[7]-times[6] : 0;')
    src=replace_once(src,'// 829C, counter ticks at 19.2 MHz',
                     '// 829C, absolute ticks. 0 = gate wait, 1 = segment preparation.')
    return src

def verify_agx_vtable(obj,digest):
    sys.path.insert(0,str(tree/'kits/XnuPrelink'))
    from kc_image import Image
    kc=project/'packages/d74ap/ipsw/22G100/kernelcache.decompressed'
    assert sha(kc)==digest=='6a90ce97f3b8927c69235a0cf01b0d01a16f36b30dcc15fcf5a0f2d695df1c9d'
    x=Image(kc.read_bytes())
    f=x.fixups()
    v=0xfffffff007d8f880
    methods=dispatch(obj,'__ZTV14AGXAccelerator')
    assert len(methods)==168 and v+8*len(methods) not in f
    for i,(symbol,attr) in enumerate(methods):
        assert tuple(f[v+8*i][1:])==attr and 'pure_virtual' not in symbol,(i,symbol)
    imports={'__ZN15IOAcceleratorESC2EPK11OSMetaClass',
             '__ZN15IOAcceleratorESD2Ev','__ZN15IOAcceleratorES10gMetaClassE'}
    assert {n for n in output('nm','-uj',obj).splitlines() if '15IOAcceleratorES' in n}==imports
    return dict(vtable=hex(v),slots=len(methods))
    i=src.index(start)
    return src[:i]+body+src[src.index(end,i):]

def fit_gmu_image(src,firmware_sha):
    # PLR110's collected Gen8.9 image requests 0x2cb60 bytes at 0x300000.
    # Keep the warmboot page after the aligned range. HFI uses regions[14].iova.
    assert firmware_sha=='259c6a9f3b59333da4d99a966dc313853b571989b35022464ceb38e9aaef4e8c'
    for original,updated in (
        ('{0x00300000, 0x2a000, true,','{0x00300000, 0x2d000, true,'),
        ('{0x0032a000, 0x01000, false,','{0x0032d000, 0x01000, false,'),
        (r'GMU init=%08x reset=%08x\n", result, reg(0x1f800)',
         r'GMU init=%08x reset=%08x fsr=%08x\n", result, reg(0x1f800), fsr')):
        assert src.count(original)==1
        src=src.replace(original,updated)
    return src

def build_gpu(a):
    boards=project/'work/board/pinned'
    b=boards/'UniXNU-ace6t'
    rev='f40f949963b5e7e9f4622ce301a36cda573add6f'
    assert output('git','-C',b,'rev-parse','HEAD')==rev
    assert not output('git','-C',b,'status','--porcelain','--untracked-files=no')
    dest=a.out/'plr-a829'
    dest.mkdir(exist_ok=True)
    package=b/'package'
    smmu=boards/'ArmSmmu4K'
    # Keep the SPI transport on its exact original interfaces. GPU TUs see
    # the patched page-table builder first via quoted includes in this dir.
    for leaf in ('ArmSmmu4K.c','ArmSmmu4K.h'):
        shutil.copyfile(smmu/leaf,dest/leaf)
    delta=package/'gpu-patches/ArmSmmu4K.patch'
    (dest/'ArmSmmu4KAliases.h').unlink(missing_ok=True)
    sp.run(['git','apply','--include=ArmSmmu4K.c','--include=ArmSmmu4K.h','--include=ArmSmmu4KAliases.h',str(delta)],cwd=dest,env={**os.environ,'GIT_CEILING_DIRECTORIES':str(dest.parent)},check=True)
    for leaf in ['Sm8750Scm.c','Sm8750Scm.h','Ace6tA829GmuDdr.cpp','Ace6tA829GpuSurvey.cpp',
                 *(x.name for x in package.glob('Ace6tA829*.h'))]:
        shutil.copyfile(package/leaf,dest/leaf)
    # BoCpuMap returns the 32-bit handle itself. Do not hand a BO the
    # read-only debug or STAT mapping token as the client ages.
    bo=dest/'Ace6tA829Buffers.h'
    bo.write_text(replace_once(bo.read_text(), '        const uint64_t id = ++serial;',
        """        if (serial == 0x8290u - 1 || serial == 0x53544154u - 1) ++serial;
        const uint64_t id = ++serial;"""))
    shutil.copyfile(smmu/'LICENSE',dest/'Smmu.LICENSE')
    (dest/'Board.SOURCE').write_text('https://github.com/zhangxucheng018/UniXNU-ace6t/tree/'+rev+
        '/package\nSPDX-License-Identifier: BSD-2-Clause-Patent\n')
    # The donor publishes a private minidump region below its ADT. Our RAM
    # boot has no such reservation. Keep the board breadcrumbs in owned BSS.
    survey=dest/'Ace6tA829GpuSurvey.cpp'
    s=section(survey.read_text(),'extern "C" int native_owner_data_stage;', 'extern "C" void ace6t_a829_gpu_survey(void) {',
              'alignas(64) static volatile uint32_t plrTrace[1024];\n')
    s=section(s,'    if (runtime && !runtime_start_ready)', '    unsigned enabled = runtime;')
    s=section(s,'    volatile uint32_t *trace = reinterpret_cast', '    ace6t_gpu_trace_pair(trace, 1848,',
              '    volatile uint32_t *trace = plrTrace;\n')
    survey.write_text(s.replace('"ace6t-gpu-client"','"plr-a829"'))
    ddr=dest/'Ace6tA829GmuDdr.cpp'
    s=section(ddr.read_text(),'void publishGpuDump(', 'void cpSnapshot(')
    s=s.replace('    publishGpuDump(record);\n','')
    s=section(s,'extern volatile int native_gpu_addon_stage', 'volatile uint32_t ace6t_a829_bootstrap_marker')
    s=section(s,'            cpDiagnostic(record,72,native_gpu_addon_stage);','            if (!runtimeLost) {')
    s=section(s,'    extern volatile uint32_t ace6t_touch_poll_count,','    memcpy(profile + 8,','    profile[4] = uint32_t(pages);\n')
    s=section(s,'                // The initialization vote','                const auto &level',
              '                // 2D scaling only, stock 500 MHz OPP on this board.\n                constexpr unsigned desktopIndex = 13;\n')
    s=s.replace('"ace6t-gpu-client"','"plr-a829"')
    assert not any(x in s for x in ('native_gpu_addon','0x81cf3000','ace6t_touch_poll_count'))
    assert '0x9959a000' in s and 'Sm8750ScmPasAuthAndReset' in s
    firmware=project/'device/gpu'
    files={p.name:sha(p) for p in firmware.glob('gen80900_*')}
    assert len(files)==4
    ddr.write_text(prepare_client_segments(fit_gmu_image(upgrade_runtime_12slot(s),files['gen80900_gmu.bin'])))
    records=(project/'work/collect.log').read_text().splitlines()
    for name,digest in files.items():
        assert any('gpu/'+name in row and digest in row for row in records)
    layout=(project/'device/live.dts').read_text()
    assert 'gpu_microcode_region@9959a000' in layout and '0x9959a000 0x00 0x2000' in layout
    asm=dest/'Ace6tA829Firmware.S'
    sp.run([sys.executable,b/'scripts/embed-a829-firmware.py','--directory',firmware,'--output',asm],check=True)
    # Place the opaque, non-executable device image in the existing kernel
    # data segment. The original 22G100 constant gap is only 0x104000.
    # The device receives a separate allocation, never a mapping of this area.
    body=asm.read_text()
    assert body.count('.section __DATA_CONST,__const')==1
    asm.write_text(body.replace('.section __DATA_CONST,__const','.section __DATA,__data'))
    obj=a.out/'Ace6tA829Firmware.o' 
    sp.run(['xcrun','clang','-target',TRIPLE,'-mkernel','-isysroot','/','-c',asm,'-o',obj],check=True)
    a.objects.append(obj)
    # Only these translation units need the extended ArmSmmu4K types.
    # Source includes stay beside each other to avoid the iOS27 headers.
    shutil.copyfile(kit/'PlrA829.cpp',dest/'PlrA829.cpp')
    shutil.copyfile(kit/'PlrA829.hpp',dest/'PlrA829.hpp')
    shutil.copyfile(kit/'Ace6tA829Runtime.h',dest/'Ace6tA829Runtime.h')
    shutil.copyfile(kit/'NativeAdrenoABI.h',dest/'NativeAdrenoABI.h')
    shutil.copyfile(kit/'PlrGpuClients.hpp',dest/'PlrGpuClients.hpp')
    shutil.copyfile(kit/'PlrA829UserClient.cpp',dest/'PlrA829UserClient.cpp')
    # map() only enqueues the mapping. Mark this BO in importSource
    # before the pending list is applied. Keep the shared client path intact.
    import plr_presenter
    for name in plr_presenter.EXPECTED:
        path=dest/name
        path.write_text(plr_presenter.adapt(name,path.read_text()))
    adreno_abi=project/'work/ios18/AdrenoMetal-bfb49d4'
    assert sha(adreno_abi/'OriginalAcceleratorABI.h')=='2eb54113be34c87f574d278716da09d00aac6211b7542b585510ef2a01d25c05'
    for unit in (dest/'ArmSmmu4K.c',dest/'Sm8750Scm.c',survey,ddr,dest/'PlrA829.cpp'):
        a.compile(unit,['-O2','-I'+str(dest),'-Wno-c99-designator','-Wno-reorder-init-list'])
    uc_obj=a.compile(dest/'PlrA829UserClient.cpp',['-O2','-I'+str(dest),'-I'+str(adreno_abi),'-Wno-c99-designator','-Wno-reorder-init-list'],late=True)
    agx=verify_agx_vtable(uc_obj,'6a90ce97f3b8927c69235a0cf01b0d01a16f36b30dcc15fcf5a0f2d695df1c9d')
    return dict(rev=rev,firmware=files,patch=sha(delta),agx=agx,source={i.name:sha(i) for i in dest.iterdir() if i.is_file()})
