// SPDX-License-Identifier: BSD-2-Clause-Patent
// Single-owner, bounded QRTR/TFTP responder. No network, filesystem, NV or DMA access.
// Wire::send copies synchronously. Only poll calls send/retire. Never re-enter this object.
#pragma once
#include <sys/errno.h>
#include "PlrMcfgReadOnly.hpp"

namespace plrmpss {
struct Tftp {
    static constexpr uint32_t Service = 0x1000, V1 = 0x4003, V3 = 0x4004, First = 0x4010;
    static constexpr unsigned Slots = 4, Depth = 12, Attempts = 5;
    static constexpr uint32_t MaxPacket = 4 + plrmcfg::kMaxBlock;
    // C11 modem_dtb.b01 /sw/core/debugtools/pd_mon/oem_process. No general /rfs alias.
    static constexpr char OemPath[] = "/rfs/readonly/firmware/image/modem_oem/qdsp6_oemsw.mbn";
    static constexpr uint32_t OemBytes = 22052248;
    static constexpr char OemSha256[] = "af36342ddec314e091f5040e1d432dc2cff5d313ec5b4e6985db641c2d773a0c";
    static constexpr uint32_t Oem = plrmcfg::kCount;
    struct Counters {
        uint64_t acknowledged;
        uint32_t started, complete, timeout, retry, busy, dropped, errors, refused, aborted;
    } stats{};
    Tftp() = default;
    Tftp(const Tftp &) = delete;
    Tftp &operator=(const Tftp &) = delete;

private:
    enum class Kind : uint8_t { Read, Ack, Abort, Reject };
    struct Input {
        uint32_t local, port, serial;
        Kind kind;
        uint16_t word;
        plrmcfg::Plan plan;
    };
    struct Transfer {
        uint32_t port, listener, serial, done;
        uint64_t progress, sentAt;
        plrmcfg::Plan plan;
        plrmcfg::Field view;
        uint16_t block;
        uint8_t attempts;
        bool retiring, repeat;
    };
    struct Error {
        uint32_t local, port;
        uint64_t began;
        uint16_t code;
    };
    plrmcfg::Field files[plrmcfg::kCount]{};
    plrmcfg::Field oem{};
    plrmcfg::Hash hash = nullptr;
    Transfer live[Slots]{};
    Input queue[Depth]{};
    Error error{};
    struct Grant {
        const uint8_t *bytes;
        uint32_t local, port, length;
    } grant{};
    unsigned head = 0, count = 0, cursor = 0;
    uint64_t clock = 0;
    uint32_t peer = 0, serial = 0;
    bool online = false, alt = false, failed = false;
    uint8_t packet[MaxPacket]{};

    static uint16_t be(const uint8_t *p) { return uint16_t(uint16_t(p[0]) << 8 | p[1]); }
    static void put(uint8_t *p, uint16_t n) { p[0] = uint8_t(n >> 8); p[1] = uint8_t(n); }
    static bool listener(uint32_t local) { return local == V1 || local == V3; }
    static bool equal(const plrmcfg::Plan &a, const plrmcfg::Plan &b) {
        return a.file == b.file && a.offset == b.offset && a.bytes == b.bytes &&
            a.block == b.block && a.timeoutMs == b.timeoutMs && a.options == b.options;
    }
    static uint32_t nextSize(const Transfer &t) {
        const uint32_t left = t.plan.bytes - t.done;
        return left < t.plan.block ? left : t.plan.block;
    }
    plrmcfg::Status parse(const uint8_t *p, uint32_t n, plrmcfg::Plan &plan) const {
        using plrmcfg::Status;
        auto rc = plrmcfg::parse(p, n, plan);
        if (rc == Status::Unknown && oem.p) {
            // parse() already checked RRQ, octet mode, terminators and the 512-byte bound.
            plrmcfg::Cursor args{p + 2, n - 2};
            plrmcfg::Field path{}, mode{};
            if (!args.take(path) || !args.take(mode) ||
                (!plrmcfg::same(path, OemPath) && !plrmcfg::same(path, OemPath + 4))) return rc;
            rc = plrmcfg::detail::options(args, Oem, OemBytes, plan);
        }
        // No 16-bit wrap extension. Exact multiples require one extra terminal DATA.
        if (rc == Status::Ok && plan.bytes / plan.block >= UINT16_MAX) return Status::Range;
        return rc;
    }
    bool ingest(uint32_t local, uint32_t node, uint32_t port, const uint8_t *bytes, uint32_t n) {
        if (!listener(local) && (local < First || local >= First + Slots)) return false;
        if (!online || failed || node != peer || !port || port >= 0xfffffffeu || !bytes ||
            n < 2 || count >= Depth || (local == V3 && !alt)) {
            ++stats.dropped;
            return true;
        }
        Input in{};
        in.local = local;
        in.port = port;
        in.kind = Kind::Reject;
        const uint16_t op = be(bytes);
        if (op == 2 || op == 3) {
            in.word = 2; // No writes, including DATA on a transfer port.
        } else if (listener(local)) {
            if (op == 5) { ++stats.dropped; return true; }
            if (op != 1) in.word = 4;
            else {
                using plrmcfg::Status;
                const auto status = parse(bytes, n, in.plan);
                if (status == Status::Ok) in.kind = Kind::Read;
                else if (status == Status::Option || status == Status::Range) in.word = 8;
                else if (status == Status::Unknown) in.word = 1;
                else in.word = 4;
            }
        } else {
            const Transfer &t = live[local - First];
            if (t.port != port || t.retiring) {
                if (op == 5) { ++stats.dropped; return true; }
                in.word = 5;
            } else if (op == 5) {
                if (n < 5 || n > 512 || bytes[n - 1]) { ++stats.dropped; return true; }
                in.kind = Kind::Abort;
                in.serial = t.serial;
            } else if (op == 4 && n == 4) {
                // Do not grant credit for an unsent or stale block, even within one RX batch.
                if (!t.attempts || be(bytes + 2) != t.block) { ++stats.dropped; return true; }
                in.kind = Kind::Ack;
                in.serial = t.serial;
                in.word = t.block;
            } else {
                in.word = 4;
            }
        }
        queue[(head + count++) % Depth] = in;
        return true;
    }

    void reject(const Input &in, uint16_t code) {
        ++stats.refused;
        if (!error.port) error = {in.local, in.port, clock, code};
        else ++stats.dropped;
    }
    void finish(Transfer &t) {
        t.retiring = true;
        t.progress = clock;
        t.view = {};
    }
    void request(const Input &in) {
        Transfer *selected = nullptr;
        for (unsigned i = 0; i < Slots; ++i) {
            Transfer &t = live[(cursor + i) % Slots];
            if (t.port == in.port) {
                if (t.retiring || t.listener != in.local || !equal(t.plan, in.plan)) {
                    reject(in, 0);
                } else if (!t.done && t.block == (t.plan.options ? 0u : 1u)) {
                    t.repeat = true;
                } else ++stats.dropped;
                return;
            }
            if (!t.port && !selected) selected = &t;
        }
        if (!selected) { reject(in, 0); return; }
        const auto &p = in.plan;
        plrmcfg::Field view{};
        if (p.file == Oem) {
            // The optional 22 MB mapping is hashed once at bind, never inside an RX poll.
            if (!oem.p || !p.bytes || p.offset >= oem.n || p.bytes > oem.n - p.offset) {
                reject(in, 2);
                return;
            }
            view = {oem.p + p.offset, p.bytes};
        } else if (p.file >= plrmcfg::kCount ||
                   plrmcfg::checkedSpan(p, files[p.file].p, files[p.file].n, hash, view) != plrmcfg::Status::Ok) {
            reject(in, 2);
            return;
        }
        if (++serial == 0) ++serial;
        Transfer &t = *selected;
        t = {};
        t.port = in.port;
        t.listener = in.local;
        t.serial = serial;
        t.progress = clock;
        t.plan = in.plan;
        t.view = view;
        t.block = in.plan.options ? 0 : 1;
        cursor = (unsigned(selected - live) + 1) % Slots;
        ++stats.started;
    }
    void consume(const Input &in) {
        if (in.kind == Kind::Reject) { reject(in, in.word); return; }
        if (in.kind == Kind::Read) { request(in); return; }
        Transfer &t = live[in.local - First];
        if (t.retiring || t.port != in.port || t.serial != in.serial) { ++stats.dropped; return; }
        if (in.kind == Kind::Abort) { ++stats.aborted; finish(t); return; }
        if (!t.attempts || t.block != in.word) { ++stats.dropped; return; }
        if (t.block) {
            const uint32_t n = nextSize(t);
            t.done += n;
            stats.acknowledged += n;
            if (n < t.plan.block) { ++stats.complete; finish(t); return; }
        }
        // Even an exact-size final block must be followed by a zero-length DATA.
        ++t.block;
        t.progress = clock;
        t.attempts = 0;
        t.repeat = false;
    }
    static void option(uint8_t *p, unsigned &at, const char *key, uint32_t value) {
        while (*key) p[at++] = uint8_t(*key++);
        p[at++] = 0;
        char decimal[10];
        unsigned n = 0;
        do { decimal[n++] = char('0' + value % 10); value /= 10; } while (value);
        while (n) p[at++] = uint8_t(decimal[--n]);
        p[at++] = 0;
    }
    unsigned encode(const Transfer &t) {
        const auto &p = t.plan;
        if (!t.block) {
            // Six fixed keys and at most ten decimal digits per value.
            static_assert(MaxPacket >= 2 + 6 * (10 + 1 + 10 + 1), "TFTP options");
            put(packet, 6);
            unsigned at = 2;
            if (p.options & 1) option(packet, at, "blksize", p.block);
            if (p.options & 2) option(packet, at, "tsize", p.file == Oem ? OemBytes : plrmcfg::kFiles[p.file].bytes);
            if (p.options & 4) option(packet, at, "seek", p.offset);
            if (p.options & 8) option(packet, at, "rsize", p.bytes);
            if (p.options & 16) option(packet, at, "wsize", 1);
            if (p.options & 32) option(packet, at, "timeoutms", p.timeoutMs);
            return at;
        }
        put(packet, 3); put(packet + 2, t.block);
        const unsigned n = nextSize(t);
        for (unsigned i = 0; i < n; ++i) packet[4 + i] = t.view.p[t.done + i];
        return 4 + n;
    }
    // Pong copies into its own workspace before the allow hook. Compare the entire copy.
    template<class Wire> int transmit(Wire &wire, uint32_t local, uint32_t port,
                                     const uint8_t *data, uint32_t n) {
        if (grant.bytes) return EPERM;
        grant = {data, local, port, n};
        const int rc = wire.send(local, peer, port, data, n);
        const bool checked = !grant.bytes;
        grant = {};
        if (!rc && !checked) { failed = true; return EPERM; }
        return rc;
    }
    template<class Wire> void drive(Wire &wire, Transfer &t, unsigned index) {
        if (!t.port) return;
        const uint32_t local = First + index;
        const uint64_t timeout = t.plan.timeoutMs;
        const bool due = t.attempts && clock - t.sentAt >= timeout;
        if (!t.retiring && ((due && t.attempts >= Attempts) ||
                            clock - t.progress >= 30000u + Attempts * timeout)) {
            ++stats.timeout;
            finish(t);
        }
        if (t.retiring) {
            const int rc = wire.retire(local);
            if (!rc) t = {};
            else if (rc == EAGAIN && clock - t.progress < 30000) ++stats.busy;
            else { ++stats.errors; failed = true; }
            return;
        }
        if (t.attempts && !due && (!t.repeat || t.attempts >= Attempts)) return;
        const auto n = encode(t);
        const int rc = transmit(wire, local, t.port, packet, n);
        if (rc == EAGAIN) { ++stats.busy; return; }
        if (rc) { ++stats.errors; finish(t); return; }
        if (t.attempts++) ++stats.retry;
        t.sentAt = clock;
        t.repeat = false;
    }

public:
    // The caller owns the immutable catalog through unbind(). Nothing is published on bind().
    bool bind(const plrmcfg::Field *catalog, size_t n, plrmcfg::Hash sha) {
        if (online || hash || !catalog || n != plrmcfg::kCount || !sha) return false;
        for (uint32_t i = 0; i < n; ++i) {
            const plrmcfg::Plan all{i, 0, plrmcfg::kFiles[i].bytes, 512, 1000, 0};
            plrmcfg::Field span{};
            if (plrmcfg::checkedSpan(all, catalog[i].p, catalog[i].n, sha, span) != plrmcfg::Status::Ok)
                return false;
        }
        for (unsigned i = 0; i < n; ++i) files[i] = catalog[i];
        hash = sha;
        return true;
    }
    // Concatenated in kFiles order, with no host pathname or supplied offsets.
    bool bindPacked(const uint8_t *data, size_t bytes, plrmcfg::Hash sha) {
        if (!data || !bytes || bytes - 1 > UINTPTR_MAX - reinterpret_cast<uintptr_t>(data)) return false;
        plrmcfg::Field catalog[plrmcfg::kCount]{};
        size_t at = 0;
        for (unsigned i = 0; i < plrmcfg::kCount; ++i) {
            const size_t n = plrmcfg::kFiles[i].bytes;
            if (n > bytes - at) return false;
            catalog[i] = {data + at, n};
            at += n;
        }
        return at == bytes && bind(catalog, plrmcfg::kCount, sha);
    }
    // Opt-in, after bind[Packed] and before start. Caller must keep this mapping
    // immutable and resident until unbind. This operation performs no publication.
    bool bindOem(const uint8_t *data, size_t bytes) {
        if (online || !hash || oem.p || bytes != OemBytes ||
            !plrmcfg::detail::matches(data, bytes, hash, OemSha256)) return false;
        oem = {data, bytes};
        return true;
    }
    template<class Wire> bool start(Wire &wire, uint32_t node, bool version3 = false) {
        if (failed || !hash || node >= 0xfffffffeu) return false;
        if (online) return peer == node && alt == version3;
        if (wire.announce(Service, 1, V1) || (version3 && wire.announce(Service, 3, V3))) return false;
        online = true;
        peer = node;
        alt = version3;
        return true;
    }
    bool allow(uint32_t service, uint32_t local, uint32_t node, uint32_t port,
               const void *data, uint32_t n) {
        if (!grant.bytes || !online || failed || service != Service || node != peer ||
            local != grant.local || port != grant.port || !data || n != grant.length) return false;
        const auto *p = static_cast<const uint8_t *>(data);
        for (unsigned i = 0; i < n; ++i) if (p[i] != grant.bytes[i]) return false;
        grant = {};
        return true;
    }
    static bool receive(void *ctx, uint32_t local, uint32_t node, uint32_t port,
                        const void *p, uint32_t n) {
        return ctx && static_cast<Tftp *>(ctx)->ingest(local, node, port, static_cast<const uint8_t *>(p), n);
    }
    template<class Wire> bool poll(Wire &wire, uint64_t nowMs) {
        if (!online || failed || nowMs < clock) return false;
        clock = nowMs;
        while (count) {
            consume(queue[head]);
            head = (head + 1) % Depth;
            --count;
        }
        if (error.port) {
            uint8_t reply[] = {0, 5, 0, 0, 'D', 'e', 'n', 'i', 'e', 'd', 0};
            put(reply + 2, error.code);
            const int rc = transmit(wire, error.local, error.port, reply, sizeof reply);
            if (rc == EAGAIN && clock - error.began < 1000) ++stats.busy;
            else { if (rc) ++stats.errors; error = {}; }
        }
        for (unsigned i = 0; i < Slots && !failed; ++i) drive(wire, live[i], i);
        return !failed;
    }
    // Discard messages already queued for a client before QRTR reassigns its port.
    void remove(uint32_t port) {
        if (!port || !online) return;
        unsigned keep = 0;
        for (unsigned i = 0; i < count; ++i) {
            const auto &in = queue[(head + i) % Depth];
            if (in.port != port) queue[(head + keep++) % Depth] = in;
            else ++stats.dropped;
        }
        count = keep;
        if (error.port == port) error = {};
        for (auto &t : live) {
            if (t.port == port && !t.retiring) { ++stats.aborted; finish(t); }
        }
    }
    void offline() {
        online = alt = failed = false;
        peer = head = count = 0;
        grant = {};
        clock = 0;
        error = {};
        for (auto &t : live) t = {};
        for (auto &in : queue) in = {};
        volatile uint8_t *wipe = packet;
        for (unsigned i = 0; i < MaxPacket; ++i) wipe[i] = 0;
    }
    void unbind() {
        offline();
        hash = nullptr;
        oem = {};
        for (auto &file : files) file = {};
    }
};
static_assert(sizeof(Tftp) < 6144, "TFTP must remain preallocated off the kernel stack");
} // namespace plrmpss
