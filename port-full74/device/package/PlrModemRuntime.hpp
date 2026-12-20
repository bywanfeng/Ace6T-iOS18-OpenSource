// SPDX-License-Identifier: BSD-2-Clause-Patent
// PLR110. One serialized owner consumes receipts, metadata and wire events.
// Only the four C ABI operations below may be called from other threads.
// All storage is zero-initialized. No call here starts or stops hardware.
#pragma once
#include <sys/errno.h>
#include "PlrMpssSnapshot.hpp"
#include "PlrMpssProtocol.hpp"

namespace plrmpss {
struct IpaPort {
    uint32_t interfaceId, producer, consumer, aggregation;
};
class Runtime {
    enum : unsigned { Auth = 0x100, Ready = 0x200, Queued = 0x400, Waiting = 0x800,
                      StatusMask = 0xff, Generation = 0x1000 };
    static constexpr uint64_t kFresh = 12000, kWait = 5000;
    uint64_t lastMs, sampledAt, started, opened;
    unsigned flags, epoch, stage, restart;
    bool sampled, fresh, havePort;
    Endpoint dpm, wda;
    IpaPort ipa;
    uint16_t sequence, dpmSequence;
    uint32_t canceledPort;
    uint16_t canceledTx;
    void cancel() {
        if (sent && (load() & Waiting)) {
            canceledPort = wda.port;
            canceledTx = sequence;
            sent = false;
        }
    }
    unsigned load() const { return __atomic_load_n(&flags, __ATOMIC_ACQUIRE); }
    void heartbeat() { __atomic_store_n(&observedMs, sampledAt, __ATOMIC_RELEASE); }
    void publish(unsigned value) {
        if (value & Auth) heartbeat();
        __atomic_store_n(&flags, epoch | value, __ATOMIC_RELEASE);
    }
    bool advance(uint64_t ms) {
        if (ms < lastMs || (stage && ms - sampledAt >= kFresh)) {
            reset();
            if (ms < lastMs) return false;
        }
        lastMs = ms;
        return true;
    }
    void finish(int error) {
        publish(Auth | Ready | unsigned(error > 255 || error < 0 ? EIO : error));
    }
    static bool sdu(const uint8_t *p, unsigned n, uint8_t type, uint16_t id, uint16_t tx) {
        return p && n >= 7 && n <= kMaxPayload && tx && p[0] == type &&
            detail::u16(p+1) == tx && detail::u16(p+3) == id && detail::u16(p+5) == n-7;
    }
    // Require distinct, complete success and format fields. Unknown optional
    // TLVs are skipped only after their bounds have been checked.
    static int result(const uint8_t *p, unsigned n, uint32_t aggregation) {
        unsigned fields = 0;
        detail::Cursor c{p+7, n-7};
        while (c.remaining) {
            const auto *h = c.take(3);
            if (!h) return EPROTO;
            const unsigned len = detail::u16(h+1);
            const auto *v = c.take(len);
            if (!v) return EPROTO;
            if (*h == 2) {
                if (len != 4 || (fields & 1)) return EPROTO;
                if (detail::u32(v)) return EIO;
                fields |= 1;
            } else if (aggregation && *h >= 0x11 && *h <= 0x13) {
                const unsigned mask = 2u << (*h - 0x11);
                if (len != 4 || (fields & mask)) return EPROTO;
                if (detail::u32(v) != (*h == 0x11 ? 2u : aggregation)) return EPROTONOSUPPORT;
                fields |= mask;
            }
        }
        return fields == (aggregation ? 15u : 1u) ? 0 : EPROTO;
    }
public:
    static constexpr uint32_t kWdaLocal = 0x5004;
    static bool currentAt(uint64_t now, uint64_t stamp) {
        return now >= stamp && now - stamp < kFresh;
    }
    unsigned generation() const { return epoch; } // owner only
    // Called only on the serial consumer of PAS receipts and SMEM. A delayed
    // log checkpoint must not be the clock for an authenticated generation.
    // In particular, don't use ready(ms) here: the initial sample and an
    // expired generation both need an observation, not a cached verdict.
    bool needsObservation() const { return stage == 2; }
    unsigned observationDelay(unsigned diagnosticMs) const {
        constexpr unsigned interval = 1000;
        static_assert(interval * 2 < kFresh);
        return needsObservation() && (!diagnosticMs || diagnosticMs > interval)
            ? interval : diagnosticMs;
    }
    void reset() {
        epoch += Generation;
        if (!epoch) epoch = Generation;
        publish(ENETDOWN);
        // A new PAS generation rejects old DPM callbacks by cookie. The WDA
        // wire has no such cookie, so never rewind its high-water mark.
        stage = 0;
        canceledPort = dpmSequence = 0;
        sent = false;
        fresh = sampled = havePort = false;
        dpm = {}; wda = {}; ipa = {};
        // Do not wrap a transaction onto a delayed response.
    }
    // This consumes Sm8750SmcResult from the actual serialized PAS caller.
    // No call site is enabled on a boot with unknown MPSS ownership.
    template<class Receipt>
    bool auth(unsigned gen, const Receipt &r, uint64_t ms) {
        if (!gen || gen != epoch || !advance(ms) || gen != epoch) return false;
        if (stage >= 2 || r.fid != 0x42000205u || r.arginfo != 1 || !r.calls ||
            r.status || r.x0 || r.x1 || r.args[0] != (stage ? 4u : 0x26u)) {
            reset();
            return false;
        }
        sampledAt = ms;
        if (++stage == 2) publish(Auth | ENETDOWN);
        return true;
    }
    void observe(const smem::Observation &o, uint64_t ms) {
        if (!advance(ms)) return;
        if (!epoch) reset();
        if (o.result != smem::Valid || !(o.items & smem::kInbound) ||
            (o.state & 0x89) || (sampled && o.restart != restart) || (fresh && !(o.state & 2))) {
            reset();
            return;
        }
        restart = o.restart;
        sampled = true;
        if (stage == 2 && (o.state & 2)) {
            sampledAt = ms;
            if (!fresh) publish(Auth | Ready | ENXIO);
            else heartbeat();
            fresh = true;
        }
    }
    // Published timestamps are checked independently of the worker. A stopped
    // worker cannot leave a positive result behind indefinitely.
    unsigned read(uint64_t ms) const {
        const unsigned word = load();
        const uint64_t tick = __atomic_load_n(&observedMs, __ATOMIC_ACQUIRE);
        if (!currentAt(ms, tick) || word != load()) return ENETDOWN;
        return word;
    }
    bool powered(uint64_t ms) const { return (read(ms) & Auth) != 0; }
    bool ready(uint64_t ms) const { return (read(ms) & Ready) != 0; }
    int status(uint64_t ms) const {
        unsigned v = read(ms);
        if (!(v & Ready)) return ENETDOWN;
        if (v & StatusMask) return int(v & StatusMask);
        const auto stamp = __atomic_load_n(&portMs,__ATOMIC_ACQUIRE);
        return ms < stamp || ms-stamp >= kFresh || v != load() ? ETIMEDOUT : 0;
    }
    void request(uint64_t ms) {
        unsigned word = read(ms);
        if (!(word & Ready) || (word & (Queued | Waiting)) || (word & StatusMask) != ENXIO) return;
        const unsigned queued = (word & ~StatusMask) | Queued | EAGAIN;
        __atomic_compare_exchange_n(&flags, &word, queued, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
    }
    void service(uint32_t id, Endpoint ep, bool add) {
        if ((id != 0x1a && id != 0x2f) || !detail::portOK(ep.port) || ep.node >= kControl) return;
        Endpoint &slot = id == 0x1a ? wda : dpm;
        if (detail::same(slot, ep) == add) return;
        cancel();
        if (id == 0x2f) havePort = false;
        slot = add ? ep : Endpoint{};
        if (fresh) publish(Auth | Ready | ENXIO);
    }
    // Passive observation of the IPA owner's request and response. No DPM
    // OPEN or WDA SET is generated by this client. Board geometry must come
    // from the same owner, never from Pong's fixed producer/consumer numbers.
    bool dpmPair(unsigned gen, Endpoint from, IpaPort geometry, const uint8_t *q, unsigned qn,
                 const uint8_t *a, unsigned an, uint64_t ms) {
        if (!gen || gen != epoch || !fresh || !dpm.port || !detail::same(from,dpm)) return false;
        if (!q || qn != 27 || geometry.producer == geometry.consumer ||
            (geometry.aggregation != 5 && geometry.aggregation != 8 && geometry.aggregation != 9)) return false;
        const uint16_t tx = detail::u16(q+1);
        if (tx <= dpmSequence || !sdu(q,qn,0,0x20,tx) || q[7]!=0x11 || detail::u16(q+8)!=17 ||
            q[10]!=1 || detail::u32(q+11)!=4 || detail::u32(q+15)!=geometry.interfaceId ||
            detail::u32(q+19)!=geometry.producer || detail::u32(q+23)!=geometry.consumer) return false;
        if (ms < lastMs || !advance(ms) || gen != epoch) return false;
        cancel();
        havePort = false;
        publish(Auth | Ready | ENXIO);
        dpmSequence = tx;
        if (!sdu(a,an,2,0x20,tx) || result(a,an,0)) return false;
        ipa = geometry;
        havePort = true;
        opened = ms;
        __atomic_store_n(&portMs,ms,__ATOMIC_RELEASE);
        return true;
    }
    bool allowed(const uint8_t *q, unsigned n) const {
        return havePort && (load() & Waiting) && !sent && n == 18 && sdu(q,n,0,0x21,sequence) &&
            q[7]==0x10 && detail::u16(q+8)==8 && detail::u32(q+10)==4 &&
            detail::u32(q+14)==ipa.interfaceId;
    }
    template<class Wire>
    void poll(Wire &wire, uint64_t ms) {
        if (!advance(ms) || !fresh) return;
        if (canceledPort) {
            wire.forget(kWdaLocal,canceledPort,canceledTx);
            canceledPort = 0;
        }
        unsigned word = load();
        if (word & Queued) {
            if (!havePort || ms-opened >= kFresh || !wda.port || wda.node != dpm.node) {
                finish(ENODEV); return;
            }
            if (sequence == 0xffff) { finish(EOVERFLOW); return; }
            ++sequence;
            started = ms;
            sent = false;
            publish(Auth | Ready | Waiting | EAGAIN);
        } else if (!(word & Waiting)) return;
        if (ms - started >= kWait || ms - opened >= kFresh) {
            if (sent) wire.forget(kWdaLocal,wda.port,sequence);
            finish(ETIMEDOUT);
            return;
        }
        if (sent) return;
        uint8_t q[18] = {0,uint8_t(sequence),uint8_t(sequence >> 8),0x21,0,11,0,0x10,8,0,4};
        for (unsigned i=0;i<4;++i) q[i+14]=uint8_t(ipa.interfaceId>>(8*i));
        const int err = wire.send(kWdaLocal,wda.node,wda.port,q,sizeof(q));
        if (err && err != EAGAIN) finish(err);
        sent = !err;
    }
    bool receive(uint32_t node, uint32_t port, const uint8_t *p, unsigned n, uint64_t ms) {
        if (!(load() & Waiting) || !sent || wda.node != node || wda.port != port ||
            !sdu(p,n,2,0x21,sequence) || ms < lastMs || !advance(ms) || !fresh) return false;
        finish(ms - started >= kWait || ms - opened >= kFresh ? ETIMEDOUT : result(p,n,ipa.aggregation));
        return true;
    }
private:
    uint64_t observedMs, portMs;
    bool sent;
};
Runtime &runtime();
uint64_t runtimeClock(const void *);
void sampleRuntime(const smem::Observation &o);
} // namespace plrmpss

extern "C" {
bool pong_modem_is_powered(void);
bool pong_modem_is_ready(void);
void pong_modem_request_data_port(void);
int pong_modem_data_port_status(void);
}
