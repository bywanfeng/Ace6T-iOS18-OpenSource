// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "PlrGpiService.h"

namespace {
using U32 = PlrGpiU32;
using U64 = PlrGpiU64;
using Service = PlrGpiService;
using Config = PlrGpiConfig;
constexpr unsigned TX = PLR_GPI_TX, RX = PLR_GPI_RX, EV = PLR_GPI_EVENTS;
constexpr unsigned SLOT = 16;
static_assert(sizeof(U32) == 4 && sizeof(U64) == 8, "GPI ABI");
#if __BYTE_ORDER__ != __ORDER_LITTLE_ENDIAN__
#error GPI rings require a little-endian target.
#endif

void barrier() {
#if defined(__aarch64__)
    __asm__ volatile("dmb osh" ::: "memory");
#else
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
#endif
}

bool take(Service *s, unsigned from) {
    return s && __atomic_compare_exchange_n(&s->state, &from, PLR_GPI_BUSY,
        false, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED);
}

void put(Service *s, unsigned state) {
    __atomic_store_n(&s->state, state, __ATOMIC_RELEASE);
}

bool overlap(PlrGpiMemory a, PlrGpiMemory b) {
    return a.iova <= b.iova ? b.iova - a.iova < a.bytes : a.iova - b.iova < b.bytes;
}

bool valid(const Config &c) {
    const PlrGpiOps &o = c.ops;
    if (!c.owner || !o.check || !o.sample || !o.sync || !o.doorbell ||
        !o.clearIeob || !o.pause || !o.stop || !c.pollLimit || c.pollLimit > 1048576 ||
        c.chipSelect > 3 || (c.config0[0] & 0xff00001fu) != 0x03000004u ||
        !(c.config0[2] & 0xffffu)) return false;
    const PlrGpiMemory *map[] = { &c.ring[TX].map, &c.ring[RX].map,
        &c.ring[EV].map, &c.buffer[TX], &c.buffer[RX] };
    for (unsigned q = 0; q < 5; ++q) {
        const PlrGpiMemory &m = *map[q];
        if (!m.iova || !m.bytes || m.iova > ~U64(0) - m.bytes) return false;
        for (unsigned j = 0; j < q; ++j)
            if (overlap(m, *map[j])) return false;
        if (q >= 3) continue;
        U64 va = reinterpret_cast<__UINTPTR_TYPE__>(c.ring[q].words);
        if (!va || (va & 15u) || va > ~U64(0) - m.bytes ||
            m.bytes < 4 * SLOT || m.bytes > 65536 * SLOT ||
            (m.bytes & (m.bytes - 1)) || (m.iova & (m.bytes - 1))) return false;
        for (unsigned j = 0; j < q; ++j) {
            U64 other = reinterpret_cast<__UINTPTR_TYPE__>(c.ring[j].words);
            if (overlap({va, m.bytes}, {other, c.ring[j].map.bytes})) return false;
        }
    }
    return true;
}

int check(const Config &c) {
    return c.ops.check(c.owner) ? PLR_GPI_REVOKED : PLR_GPI_OK;
}

// Once stopped, this object cannot re-arm any DMA, even if stop succeeds.
int shutdown(Service *s, int reason) {
    const Config &c = s->cfg;
    s->fault = reason;
    if (reason == PLR_GPI_REVOKED || check(c) || c.ops.stop(c.owner)) {
        if (!reason) s->fault = PLR_GPI_STOP;
        put(s, PLR_GPI_HELD);
        return reason ? reason : PLR_GPI_STOP;
    }
    barrier();
    put(s, PLR_GPI_DRAINED);
    return reason;
}

unsigned wrap(const Config &c, unsigned ring, unsigned n) {
    return n & (c.ring[ring].map.bytes / SLOT - 1);
}

U64 address(const Config &c, unsigned ring, unsigned index) {
    return c.ring[ring].map.iova + U64(index) * SLOT;
}

int snapshot(const Config &c, unsigned rp[3]) {
    PlrGpiSnapshot hw = {};
    if (check(c)) return PLR_GPI_REVOKED;
    if (c.ops.sample(c.owner, &hw)) return PLR_GPI_IO;
    barrier();
    for (unsigned q = 0; q < 3; ++q) {
        U64 off = hw.rp[q] - c.ring[q].map.iova;
        if (off >= c.ring[q].map.bytes || off % SLOT) return PLR_GPI_POINTER;
        rp[q] = unsigned(off / SLOT);
    }
    return PLR_GPI_OK;
}

int bell(const Config &c, unsigned ring, unsigned index) {
    if (check(c)) return PLR_GPI_REVOKED;
    U64 ptr = address(c, ring, index);
    barrier();
    return c.ops.doorbell(c.owner, ring, U32(ptr), U32(ptr >> 32)) ?
        PLR_GPI_IO : PLR_GPI_OK;
}

int publish(const Config &c, unsigned ring, unsigned slot, const U32 *tre) {
    if (check(c)) return PLR_GPI_REVOKED;
    volatile U32 *dst = c.ring[ring].words + slot * 4;
    for (unsigned j = 0; j < 4; ++j) dst[j] = tre[j];
    return c.ops.sync(c.owner, ring, slot) ? PLR_GPI_IO : PLR_GPI_OK;
}

U64 pair(const U32 *words) {
    return U64(words[0]) | (U64(words[1]) << 32);
}

bool request(const Config &c, const U32 *tx, const U32 *rx, unsigned n) {
    if (!n || n > 0xffffffu || n > c.buffer[TX].bytes ||
        tx[0] != c.config0[0] || tx[1] != c.config0[1] || tx[2] != c.config0[2] ||
        tx[3] != 0x00220001u || tx[4] != ((c.chipSelect << 8) | (rx ? 3u : 1u)) ||
        tx[5] || tx[6] != (rx ? n : 0u) || tx[7] != (rx ? 0x00200801u : 0x00200001u) ||
        tx[10] != n) return false;
    if (tx[11] == 0x00110200u) {
        if (n > 8) return false;
    } else if (tx[11] != 0x00100200u || pair(tx + 8) != c.buffer[TX].iova) return false;
    return !rx || (rx[3] == 0x00100000u && rx[2] == n &&
        n <= c.buffer[RX].bytes && pair(rx) == c.buffer[RX].iova);
}

int consume(Service *s, unsigned want, bool immediate, unsigned n) {
    const Config &c = s->cfg;
    unsigned slot = s->next[EV];
    if (check(c)) return PLR_GPI_REVOKED;
    if (c.ops.sync(c.owner, EV, slot)) return PLR_GPI_IO;
    if (check(c)) return PLR_GPI_REVOKED;
    barrier();
    const volatile U32 *src = c.ring[EV].words + slot * 4;
    U32 e[4];
    for (unsigned j = 0; j < 4; ++j) e[j] = src[j];
    unsigned q = s->lastChannel = e[3] >> 24;
    unsigned type = s->lastType = (e[3] >> 16) & 255u;
    unsigned code = s->lastCode = e[2] >> 24;
    s->lastStatus = e[3] & 0xffffu;
    s->lastLength = e[2] & (type == 0x30 ? 15u : 0xffffffu);
    if (q > RX || !(want & (1u << q)) || (s->done & (1u << q))) return PLR_GPI_STALE;
    if ((code != 1 && code != 2) || s->lastStatus) return PLR_GPI_EVENT;
    unsigned terminal = wrap(c, q, s->next[q] - 1);
    if (type == 0x22) {
        if (pair(e) != address(c, q, terminal)) return PLR_GPI_STALE;
    } else if (type == 0x30) {
        if (q != TX || !immediate || (e[2] & 0xf0u)) return PLR_GPI_EVENT;
        if (((e[2] >> 8) & 0xffffu) != terminal) return PLR_GPI_STALE;
    } else return PLR_GPI_EVENT;
    if (s->lastLength != n) return PLR_GPI_LENGTH;
    s->done |= 1u << q;
    s->next[EV] = wrap(c, EV, slot + 1);
    return PLR_GPI_OK;
}

int run(Service *s, const U32 *tx, const U32 *rx, unsigned n) {
    const Config &c = s->cfg;
    unsigned rp[3], start[2] = {s->next[TX], s->next[RX]};
    unsigned count[2] = {3, rx ? 1u : 0u};
    const unsigned want = rx ? 3u : 1u;
    if (!request(c, tx, rx, n)) return PLR_GPI_FORMAT;
    int err = snapshot(c, rp);
    if (err) return err;
    for (unsigned q = 0; q < 3; ++q)
        if (rp[q] != s->next[q]) return PLR_GPI_STALE;

    if (rx && (err = publish(c, RX, start[RX], rx))) return err;
    for (unsigned j = 0; j < count[TX]; ++j)
        if ((err = publish(c, TX, wrap(c, TX, start[TX] + j), tx + 4 * j))) return err;
    for (unsigned q = 0; q < 2; ++q)
        s->next[q] = wrap(c, q, start[q] + count[q]);
    if ((err = bell(c, TX, s->next[TX]))) return err;
    if (rx && (err = bell(c, RX, s->next[RX]))) return err;

    unsigned progress[2] = {};
    for (unsigned poll = 0; poll < c.pollLimit; ++poll) {
        if ((err = snapshot(c, rp))) return err;
        // Only two completions can be accepted. Re-sample after each IEOB clear.
        for (;;) {
            for (unsigned q = 0; q < 2; ++q) {
                unsigned done = wrap(c, q, rp[q] - start[q]);
                if (done < progress[q] || done > count[q]) return PLR_GPI_POINTER;
                progress[q] = done;
            }
            if (s->next[EV] == rp[EV]) break;
            do {
                if ((err = consume(s, want, tx[11] == 0x00110200u, n))) return err;
            } while (s->next[EV] != rp[EV]);
            if ((err = bell(c, EV, wrap(c, EV, s->next[EV] - 1)))) return err;
            if (check(c)) return PLR_GPI_REVOKED;
            if (c.ops.clearIeob(c.owner)) return PLR_GPI_IO;
            if ((err = snapshot(c, rp))) return err;
        }
        if (s->done == want && rp[TX] == s->next[TX] && rp[RX] == s->next[RX]) {
            barrier();
            return check(c);
        }
        if (poll + 1 < c.pollLimit) {
            if (check(c)) return PLR_GPI_REVOKED;
            if (c.ops.pause(c.owner)) return PLR_GPI_TIMEOUT;
        }
    }
    return PLR_GPI_TIMEOUT;
}
} // namespace

unsigned plr_gpi_state(const PlrGpiService *s) {
    return s ? __atomic_load_n(&s->state, __ATOMIC_ACQUIRE) : unsigned(PLR_GPI_HELD);
}

int plr_gpi_valid(const PlrGpiConfig *config) { return config && valid(*config); }

int plr_gpi_open(PlrGpiService *s, const PlrGpiConfig *config) {
    if (!config || !valid(*config)) return PLR_GPI_ARG;
    if (!take(s, PLR_GPI_NEW)) return PLR_GPI_UNAVAILABLE;
    // Keep the freestanding target independent of libc. Copy typed callback
    // fields individually to preserve function pointer authentication.
    Config &dst = s->cfg;
    dst.owner = config->owner;
    dst.ops.check = config->ops.check;
    dst.ops.sample = config->ops.sample;
    dst.ops.sync = config->ops.sync;
    dst.ops.doorbell = config->ops.doorbell;
    dst.ops.clearIeob = config->ops.clearIeob;
    dst.ops.pause = config->ops.pause;
    dst.ops.stop = config->ops.stop;
    for (unsigned q = 0; q < 3; ++q) {
        dst.ring[q].words = config->ring[q].words;
        dst.ring[q].map.iova = config->ring[q].map.iova;
        dst.ring[q].map.bytes = config->ring[q].map.bytes;
        dst.config0[q] = config->config0[q];
        if (q < 2) {
            dst.buffer[q].iova = config->buffer[q].iova;
            dst.buffer[q].bytes = config->buffer[q].bytes;
        }
    }
    dst.chipSelect = config->chipSelect;
    dst.pollLimit = config->pollLimit;
    unsigned rp[3];
    int err = snapshot(s->cfg, rp);
    if (err) return shutdown(s, err);
    for (unsigned q = 0; q < 3; ++q)
        if (rp[q] || s->next[q]) return shutdown(s, PLR_GPI_STALE);
    err = bell(s->cfg, EV, wrap(s->cfg, EV, ~0u));
    if (err) return shutdown(s, err);
    put(s, PLR_GPI_READY);
    return PLR_GPI_OK;
}

int plr_gpi_exchange(void *ctx, const PlrGpiU32 *txWords, unsigned txCount,
                     const PlrGpiU32 *rxWords, unsigned rxCount, unsigned bytes) {
    auto *s = static_cast<Service *>(ctx);
    if (!take(s, PLR_GPI_READY)) return PLR_GPI_UNAVAILABLE;
    s->done = s->lastType = s->lastChannel = s->lastCode = s->lastStatus = s->lastLength = 0;
    if (txCount != 3 || !txWords || rxCount > 1 || (rxCount && !rxWords))
        return shutdown(s, PLR_GPI_ARG);
    U32 tx[12], rx[4];
    for (unsigned i = 0; i < 12; ++i) tx[i] = txWords[i];
    if (rxCount) for (unsigned i = 0; i < 4; ++i) rx[i] = rxWords[i];
    int err = run(s, tx, rxCount ? rx : nullptr, bytes);
    if (err) return shutdown(s, err);
    put(s, PLR_GPI_READY);
    return PLR_GPI_OK;
}

int plr_gpi_close(PlrGpiService *s) {
    return take(s, PLR_GPI_READY) ? shutdown(s, PLR_GPI_OK) : PLR_GPI_UNAVAILABLE;
}
