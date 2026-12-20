# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Build the R64 ADSP control profile after the existing motion adapter.

Keep the pinned board's ADSP, APM, muted TFA probe, motion and WPSS ordering.
Replace hardcoded DMA and the blocking FastRPC loop with our checked owner
and event-driven transport. No boot option can grant page ownership.
"""


def adapt(text: str) -> str:
    def cut(start, end, replacement=''):
        nonlocal text
        if text.count(start) != 1 or text.count(end) != 1:
            raise ValueError(f'ADSP observation anchor changed: {start}')
        i, j = text.index(start), text.index(end)
        if j <= i:
            raise ValueError(f'ADSP observation anchor order changed: {start}')
        text = text[:i] + replacement + text[j:]

    def single(old, new):
        nonlocal text
        if text.count(old) != 1:
            raise ValueError(f'ADSP observation source changed: {old}')
        text = text.replace(old, new)

    cut('#include "Adsp/Ace6tAudioDma.h"', '#include "Adsp/QcomMdt.h"',
        '#include <pexpert/device_tree.h>\n#include "PlrAudioDiagnostic.hpp"\n#include "PlrAudioRoute.hpp"\n#include "PlrAudioRuntime.hpp"\n')
    cut('extern "C" volatile int native_ace6t_audio_mount_stage', 'void ace6t_wifi_survey_start(unsigned stage);')
    cut('void pcmTrace(', 'template <typename Poll>\nbool waitMs(')
    cut('Ace6tAudioFastRpc *activeAudioRpc;', 'enum SpeakerField : unsigned {')
    cut('uint8_t graphPacket[', 'void speakerLog(')
    cut('void rpcTrace(', 'uint64_t scmNow(void *)', r'''// No FastRPC transactions. This APM bootstrap precedes the separately bound worker.
uint8_t plrAudioStorage[4 * 128];
bool plrSpfSent, plrGprLost, plrApmLate;
unsigned plrApmStep, plrSpfSentCount, plrRouteMismatch;
uint64_t plrAudioNow() {
    uint64_t ns;
    absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
    return ns / 1000000;
}
void plrGprState(void *, QcomGlinkChannel *, int up) {
    if (!up) plrGprLost = true;
}
void gprReceive(void *, QcomGlinkChannel *, const uint8_t *data, uint32_t size) {
    if (apm.state == SpfReady) return;
    GprPacket p{};
    if (!plrSpfSent || plrGprLost || gpr_decode(data, size, &p) != GprOk || p.size != size ||
        p.dst_domain != GPR_DOMAIN_APPS || p.src_domain != GPR_DOMAIN_ADSP ||
        p.src_port != GPR_PORT_APM || p.dst_port != apm.port) {
        ++plrRouteMismatch;
        return;
    }
    gpr_spf_receive(&apm, data, size);
}

// The limit applies to observations on the owner CPU, not arrival time at the peer.
// Keep unrelated waits in PAS, power and SMP2P paths intact.
template <typename Poll>
int plrApmWait(unsigned limit, Poll poll) {
    const uint64_t start = plrAudioNow();
    for (unsigned n = 0;; ++n) {
        if (plrAudioNow() - start > limit) { plrApmLate = true; return ETIMEDOUT; }
        const bool done = poll();
        if (link.broken || plrGprLost) return EPIPE;
        const auto ms = plrAudioNow() - start;
        if (ms > limit) { plrApmLate = true; return ETIMEDOUT; }
        if (done) return 0;
        if (ms >= limit || n >= limit / 5) return ETIMEDOUT;
        IOSleep(5);
    }
}

int prepareApm(Ace6tSmemBus &bus, bool observeRpc, QcomGlinkChannel *&rpc) {
    plrApmStep = 1;
    plrGprLost = plrSpfSent = plrApmLate = false;
    plrSpfSentCount = plrRouteMismatch = 0;
    gpr_spf_init(&apm, GPR_PORT_APM, 3);
    const int status = bus.initGlink(link, kLpAssClient);
    if (status) return status;
    plr_motion_open(&link);
    if (observeRpc) {
        const QcomGlinkClient passive{};
        rpc = qcom_glink_channel(&link, "fastrpcglink-apps-dsp", 128, 4, plrAudioStorage,
                                 &passive, nullptr, 0);
    }
    plrApmStep = 2;
    const QcomGlinkClient receive{plrGprState, gprReceive};
    auto *channel = qcom_glink_channel(&link, "adsp_apps", 512, 4, apmStorage, &receive, nullptr, 0);
    if (!channel) return ENOMEM;
    auto poll = [&] {
        bus.pollGlink(link);
        plr_motion_poll(false);
        store(GlinkState, (link.version_agreed ? 1u : 0u) | (channel->up ? 2u : 0u) | (link.broken ? 4u : 0u));
        store(GlinkRxCount, link.rx_messages);
        store(GlinkTxCount, link.tx_messages);
    };
    if (const int rc = plrApmWait(2500, [&]{ poll(); return channel->up != 0; })) return rc;
    store(Stage, ChannelReady);
    for (unsigned request = 0; request < 3 && apm.state != SpfReady; ++request) {
        plrApmStep = 3;
        uint8_t packet[GPR_HEADER_BYTES];
        const uint32_t size = gpr_spf_next(&apm, packet);
        if (!size) return EPROTO;
        int sent = QcomGlinkAgain;
        const int tx = plrApmWait(1500, [&] {
            poll();
            if (link.broken || plrGprLost) return true;
            sent = qcom_glink_send(&link, channel, packet, size);
            return sent != QcomGlinkAgain;
        });
        if (tx) return tx;
        if (sent != QcomGlinkOk) return EIO;
        plrSpfSent = true;
        ++plrSpfSentCount;
        plrApmStep = 4;
        const int rx = plrApmWait(1500, [&]{ poll(); return apm.state != SpfWaiting; });
        plrSpfSent = false;
        store(GprRequests, apm.queries);
        store(GprResponses, apm.answers);
        store(GprOpcode, apm.last_opcode);
        store(GprStatus, apm.last_status);
        if (rx == EPIPE) return rx;
        if (rx && apm.state != SpfWaiting) return rx;
        if (apm.state == SpfWaiting) gpr_spf_timeout(&apm);
    }
    if (apm.state != SpfReady) {
        if (apm.timeouts == apm.queries) return ETIMEDOUT;
        if (apm.errors) return EPROTO;
        return EAGAIN;
    }
    store(Stage, ApmReady);
    plrApmStep = 5;
    return 0;
}

int queryApm(Ace6tSmemBus &bus, bool eligible = false) {
    plraudio::Diagnostic d{};
    DTEntry node;
    const void *data = nullptr;
    unsigned size = 0;
    const bool map = SecureDTLookupEntry(nullptr, "/chosen/memory-map", &node) == kSuccess;
    const bool property = map && SecureDTGetProperty(node, "AudioPdHeap", &data, &size) == kSuccess;
    d.inspect(map, property, data, size);
    unsigned enabled = 0;
    const bool requested = PE_parse_boot_argn("ace6t-adsp-tfa-rpc", &enabled, sizeof(enabled)) && enabled == 1;
    QcomGlinkChannel *rpc = nullptr;
    const auto start = plrAudioNow();
    const int status = prepareApm(bus, requested && eligible, rpc);
    d.prepare(status, requested, eligible, rpc != nullptr);
    auto report = [&](unsigned phase) {
        IOLog("PLR audio v1 phase=%u apm=%d rpc=%u heap=%u pool4m=%u wait_ms=%u polls=%u rc=%d assign=0 audio_dma=0 play=0\n",
              phase, d.apm, unsigned(d.rpc), unsigned(d.heap), d.pool4m, d.waitMs, d.polls, d.result());
    };
    if (d.rpc == plraudio::Pending) {
        report(1);
        d.wait([] {
            uint64_t ns;
            absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
            return ns / 1000000;
        }, [&] {
            bus.pollGlink(link);
            plr_motion_poll(false);
            return (link.broken || plrGprLost) ? plraudio::Broken : rpc->up ? plraudio::Up : plraudio::Pending;
        }, [] { IOSleep(5); });
    }
    unsigned available = 0;
    if (rpc && rpc->up && !link.broken)
        for (const auto &it : rpc->remote)
            if (it.valid && !it.busy && it.size >= 40) ++available;
    IOLog("PLR apm v1 step=%u ms=%llu sent=%u answers=%u errors=%u timeouts=%u ignored=%u mismatch=%u lost=%u broken=%u tx40=%u dxewin=%u late=%u last=%u\n",
          plrApmStep, static_cast<unsigned long long>(plrAudioNow() - start), plrSpfSentCount,
          apm.answers, apm.errors, apm.timeouts, apm.ignored, plrRouteMismatch, unsigned(plrGprLost),
          unsigned(link.broken), available, d.dxeWindow, unsigned(plrApmLate) | ((d.waitMs > 3000) ? 2u : 0u), apm.last_status);
    report(2);
    return d.result();
}

''')
    # Confirm AMPE is clear on *each* chip before the existing muted
    # startup can continue. Reuse the same C11 register already read above.
    single('        if (!otpRead) status = awake ? EIO : ETIMEDOUT;',
           """        if (!otpRead) status = awake ? EIO : ETIMEDOUT;
        else if (!readWord(address, 0x00, control) || (control & 0x0008u)) status = EIO;
        else {
            plraudio::SpeakerHealth sample{};
            const bool sampled=sample.readRegisters(chip,[&](unsigned addr,unsigned reg,uint16_t &value) {
                return readWord(static_cast<uint8_t>(addr),static_cast<uint8_t>(reg),value);
            });
            IOLog("PLR atfa v1 chip=%u read=%u revision=%x control=%x flags0=%x flags1=%x manager=%x flags3=%x\\n",
                  chip,unsigned(sampled),unsigned(sample.revision),unsigned(sample.control),
                  unsigned(sample.flags0),unsigned(sample.flags1),unsigned(sample.manager),unsigned(sample.flags3));
            if (sampled && (sample.revision!=revision || (sample.control & 0x0008u))) status=EIO;
        }""")
    single('    Ace6tAudioDma dma(amplifierProbe == 6 ? kPlaybackSlots : 1);\n', '')
    single('        Ace6tAudioFastRpc rpc(bus, link, scm, flushMetadata, rpcTrace, readAudioModule);\n', '')
    single('                status = sensorsOnly ? queryApm(bus) : queryApm(bus, &dma, &rpc);',
           '                status = queryApm(bus, !sensorsOnly);')
    # No audio DMA provider is installed. Retain inherited PAS stop and
    # shutdown result accounting, including metadata cleanup.
    single('        bool dspStopped = !ready;\n', '')
    single('                if (loaded.pas == kPasAdsp) dspStopped = stop == 0;\n', '')
    cut('        if (dspStopped) {', '        voteRails(rsc, db, false);')
    single('void maintainMotion(Ace6tSmemBus &bus) {', r'''// Inspect the mounted ACDB export once, after releasing WPSS. This
// owner also dispatches protected audio once the domain lease has been verified.
plraudio::route::Plan plrRoute;
// Passive sensor-only and inherited DSP paths have no route owner.
struct PlrRouteHooks {
    bool (*record)(const uint8_t *, uint32_t);
    void (*poll)(QcomGlink &, unsigned, unsigned, unsigned, uint64_t, bool);
} plrRouteHooks;
unsigned plrInspectRoute() {
    const auto read = [](const plraudio::route::File &f, uint8_t *buffer) {
        char path[96];
        const int n = snprintf(path, sizeof(path), "%s%s", kFirmwarePath, f.name);
        if (n < 0 || static_cast<unsigned>(n) >= sizeof(path)) return ENAMETOOLONG;
        FirmwareFile file;
        if (const int rc = file.open(path)) return rc;
        if (file.size != f.bytes) return EINVAL;
        return sheng_fw_read(file.handle, 0, buffer, f.bytes);
    };
    const auto inspect = [](const uint8_t *packet, uint32_t n) {
        GprPacket p{};
        if (gpr_decode(packet, n, &p) != GprOk || p.size != n || p.payload_bytes < 16 ||
            p.src_domain != GPR_DOMAIN_APPS || p.dst_domain != GPR_DOMAIN_ADSP ||
            (p.opcode != plraudio::route::kOpen && p.opcode != plraudio::route::kConfig)) return false;
        uint32_t header[4];
        __builtin_memcpy(header, p.payload, sizeof(header));
        return !header[0] && !header[1] && !header[2] && header[3] == p.payload_bytes - 16 &&
               (!plrRouteHooks.record || plrRouteHooks.record(packet, n));
    };
    const auto start = plrAudioNow();
    const int rc = plrRoute.build(GPR_MAX_PACKET, read, inspect);
    IOLog("PLR aroute v1 file=%u records=%u packets=%u max=%u rc=%d ms=%llu sent=0 play=0\n",
          plrRoute.index, plrRoute.records, plrRoute.packets, plrRoute.largest,
          rc, static_cast<unsigned long long>(plrAudioNow() - start));
    return rc ? 0u : plrRoute.largest;
}

void maintainMotion(Ace6tSmemBus &bus) {''')
    single('    startPendingWifi();\n    while (!link.broken && plr_motion_poll(true)) {',
           r'''    startPendingWifi();
    plraudio::route::Monitor monitor{plrAudioNow(), 0};
    unsigned need = 0;
    const auto observe = [&] {
        if (plrRouteHooks.poll)
            plrRouteHooks.poll(link,need,plrRoute.packets,plrRoute.records,plrAudioNow(),plrGprLost);
        if (monitor.done()) return;
        const auto now = plrAudioNow();
        if (!monitor.due(now)) return;
        plraudio::route::Credits credits{};
        credits.sample(link);
        IOLog("PLR acredit v1 ms=%llu online=%u tx40=%u gpr=%u need=%u sent=0\n",
              static_cast<unsigned long long>(now - monitor.start),
              credits.online, credits.rpc, credits.gpr, need);
    };
    if (apm.state == SpfReady && !plrGprLost && !link.broken) need = plrInspectRoute();
    observe();
    while (!link.broken && plr_motion_poll(true)) {''')
    single('        bus.pollGlink(link);\n    }\n    plr_motion_finish();',
           '        bus.pollGlink(link);\n        observe();\n    }\n    plr_motion_finish();')
    # Retain the exact ACDB bytes and encode VI before speaker start. The
    # worker keeps Wi-Fi and motion live during all transport transactions.
    single('int runAdsp() {', r'''int runAdsp() {
    const auto plrArmAudio=[] {
        char path[96];
        const int n=snprintf(path,sizeof(path),"%splr110-tfa-speaker.bin",kFirmwarePath);
        FirmwareFile file;
        uint8_t profile[608];
        const bool valid=n>0 && static_cast<unsigned>(n)<sizeof(path) && !file.open(path) &&
            file.size==sizeof(profile) && !sheng_fw_read(file.handle,0,profile,sizeof(profile)) &&
            plraudio::tfaProfile(profile,sizeof(profile));
        IOLog("PLR aprotect v1 muted=1 profile=%u vi_live=0 play=0\n",unsigned(valid));
        plraudio::transport.reset();
        plraudio::playback.reset();
        if (!valid || !plraudio::playback.install(profile,sizeof(profile))) return;
        plraudio::lastDsp=~0u;
        if (__atomic_load_n(&plraudio::reserved,__ATOMIC_ACQUIRE) && plraudio::adsp::Transport::router(link)) {
#if defined(KERNEL) && defined(__arm64__)
            if (!plraudio::tfa::plr_tfa_stage(&plraudio::bootLease,profile,sizeof(profile))) return;
#endif
            plraudio::surveyRpc(plraudio::bootLease);
            const auto read=[](const char *name,uint8_t *dst,unsigned length) {
                char location[96];
                const int count=snprintf(location,sizeof(location),"%s%s",kFirmwarePath,name);
                FirmwareFile module;
                if (count<=0 || static_cast<unsigned>(count)>=sizeof(location) ||
                    module.open(location) || module.size!=length) return EINVAL;
                return sheng_fw_read(module.handle,0,dst,length);
            };
            plraudio::transport.prepare(link,plrAudioNow,read);
        }
        plraudio::program.reset();
        plraudio::lastPhase=~0u;
        plrRouteHooks.record=[](const uint8_t *wire,uint32_t bytes) {
            return plraudio::program.record(wire,bytes);
        };
        plrRouteHooks.poll=plraudio::progress;
    };''')
    single('                status = queryApm(bus, !sensorsOnly);\n                maintainMotion(bus);',
           """                status = queryApm(bus, !sensorsOnly);
                if (!sensorsOnly && amplifierProbe == 6 && status == ENOTSUP &&
                    apm.state == SpfReady && !plrGprLost && !link.broken && plr_motion_opened()) {
                    startPendingWifi();
                    plrArmAudio();
                }
                maintainMotion(bus);
                plrRouteHooks = {};
                plraudio::transport.stop();
#if defined(KERNEL) && defined(__arm64__)
                plraudio::tfa::plr_tfa_end();
#endif
                plraudio::intent.close();
                plraudio::program.fail();""")
    single('    while (!link.broken && plr_motion_poll(true)) {\n        IOSleep(5);',
           '''    // progress() has just validated the DMA grant and both channels in
    // Transport::tick. A motion timeout must not tear down a bound route.
    // NoOwner, stale hooks and unavailable channels cannot extend this loop.
    uint64_t grace = 0;
    unsigned gracePolls = 0;
    const auto audioOwnsWorker = [&] {
        using Driver = plraudio::adsp::Transport;
        using Output = plraudio::Playback;
        const auto &d = plraudio::transport;
        const auto &p = plraudio::playback;
        if (!need || !plrRouteHooks.poll || plrGprLost || !link.version_agreed ||
            d.play != &p || d.program != &plraudio::program ||
            !d.channel || !d.channel->up || !d.gpr || !d.gpr->up ||
            d.state < Driver::Starting || d.state > Driver::Online ||
            p.phase < Output::Armed || p.phase >= Output::Closed) return false;
        if (d.state == Driver::Online && p.phase >= Output::Map) return true;
        // Bound RPC startup or the brief Online -> supervisor join gap.
        // Never extend this allowance on a stalled clock or repeated polls.
        const auto now = plrAudioNow();
        if (!grace) grace = now + 3000;
        return now < grace && ++gracePolls <= 600;
    };
    while (!link.broken) {
        const bool motion = plr_motion_poll(true);
        if (link.broken || (!motion && !audioOwnsWorker())) break;
        if (motion) { grace = 0; gracePolls = 0; }
        IOSleep(plraudio::playback.phase==plraudio::Playback::Live ? 1 : 5);''')
    for forbidden in ('Ace6tAudioDma', 'Ace6tAudioFastRpc', 'Sm8750ScmAssignMemory',
                      'probeTfaRpc', 'probeProtectedSpeaker', 'ace6t_audio_publish',
                      'probeSpeakerGraph', 'probeViOpen', 'readAudioModule', 'audioRpc'):
        if forbidden in text:
            raise ValueError('unexpected retained audio path ' + forbidden)
    if text.count('maintainMotion(bus);') != 2 or text.count('probeAmplifiers(db, rsc,') != 1:
        raise ValueError('muted TFA or motion integration changed')
    return text


def adapt_service(text: str) -> str:
    """Use a frame-qualified acknowledgement on the private kernel side only."""
    def replace(old, new):
        nonlocal text
        if text.count(old) != 1:
            raise ValueError(f'Ace6tAudioService staging anchor changed: {old}')
        text = text.replace(old, new)

    replace('#include "Ace6tAudioAbi.h"', '#include "PlrAudioPcm.hpp"')
    replace('uint32_t checked;', 'uint32_t checked;\nplraudio::Output plrOutput;')
    replace('        } else if (outputOwner != client) {', '''        } else if (outputOwner && outputOwner != client) {
            // Do not reset an active producer from another server. Close and
            // stop release ownership before the next server may start.
            status = kIOReturnExclusiveAccess;
        } else if (!outputOwner) {
            plrOutput.reset();''')
    replace('            // Allow clean handoff when mediaserverd/audiomxd restarts so audio never locks silent!\n', '')
    replace('            __atomic_add_fetch(&control->out_seq, 1, __ATOMIC_RELEASE);',
            '''            // Zero is reserved for an invalid receipt.
            if (!__atomic_add_fetch(&control->out_seq, 1, __ATOMIC_RELEASE))
                __atomic_store_n(&control->out_seq, 2u, __ATOMIC_RELEASE);''')
    replace('    } else if (outputOwner == client) {', '''    } else if (outputOwner == client) {
        plrOutput.reset();''')
    begin = text.index('extern "C" bool ace6t_audio_period(')
    end = text.index('extern "C" void ace6t_audio_retire()', begin)
    if 'BUILD133_AUDIO_GAIN_12DB' not in text[begin:end]:
        raise ValueError("Unexpected upstream PCM converter")
    # The old seq-only completion cannot distinguish adjacent DSP slots. Use
    # distinct symbols to prevent an old caller silently linking to a new ABI.
    text = text[:begin] + r'''extern "C" bool plr_audio_stage_period(uint8_t *pcm, unsigned capacity, unsigned ahead,
                                      plraudio::Receipt *ticket) {
    if (!ticket || !controlLock) return false;
    IOLockLock(controlLock);
    const bool ok = plrOutput.stage(*control, *ring, ahead, pcm, capacity, *ticket);
    IOLockUnlock(controlLock);
    return ok;
}

extern "C" bool plr_audio_complete_period(plraudio::Receipt ticket) {
    if (!controlLock) return false;
    IOLockLock(controlLock);
    const bool ok = plrOutput.complete(*control, ticket);
    IOLockUnlock(controlLock);
    return ok;
}

''' + text[end:]
    replace('    outputOwner = nullptr;\n    __atomic_store_n(&control->state, 0,',
            '    outputOwner = nullptr;\n    plrOutput.reset();\n    __atomic_store_n(&control->state, 0,')
    replace('if (controlLock) IOLockFree(controlLock);',
            'if (controlLock) { IOLockFree(controlLock); controlLock = nullptr; }')
    return text
