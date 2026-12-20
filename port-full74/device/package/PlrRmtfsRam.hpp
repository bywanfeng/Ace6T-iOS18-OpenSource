// SPDX-License-Identifier: BSD-2-Clause-Patent
// Single-owner RMTFS storage model. No transport, allocator, filesystem, DMA,
// or persistence. All offsets in a transfer refer to validated local buffers.
#pragma once
#include <stdint.h>
#include <stddef.h>

namespace plrrmtfs {
constexpr size_t kSector = 512, kDirty = 256, kMaxTransfer = 128, kMaxVectors = 32;
constexpr size_t kMaxImage = 64u * 1024u * 1024u;
enum class Slot : uint8_t { Shared, A, B };
enum class Status : uint8_t {
    Ok, BadArgument, NotReady, WrongNode, WrongSlot, Unknown, Duplicate,
    Stale, Bounds, Capacity, Overlap, VolatileOnly
};
enum class Volume : uint8_t { Fs1, Fs2, Fsc, Fsg, Static, Dynamic, Count };
constexpr unsigned kVolumes = unsigned(Volume::Count);
struct Text { const char *p; size_t n; };
template<size_t N> constexpr Text text(const char (&s)[N]) { return {s, N - 1}; }
struct Handle { uint32_t generation, caller; };
struct Vector { uint32_t sector, count; size_t bufferOffset; };
struct Source { const uint8_t *bytes; uint32_t sectors, caller; };
struct Store {
    // Zero-initialize once, place off stack and serialize access. Bindings
    // and pool are borrowed, immutable in shape, and valid until shutdown.
    Store() = default;
    Store(const Store &) = delete;
    Store &operator=(const Store &) = delete;
    Source source[kVolumes];
    uint8_t *pool;
    uint32_t generation, node, lastCaller;
    Slot active;
    unsigned used, limit, openCount, handleLimit;
    uint32_t keys[kDirty];
    const void *server; // one lease owner, established after provisioning
};
static_assert(sizeof(Store) <= 1280, "bounded metadata only");

namespace detail {
inline bool equal(Text a, Text b) {
    if (!a.p || !b.p || a.n != b.n) return false;
    for (size_t i = 0; i < a.n; ++i) if (a.p[i] != b.p[i]) return false;
    return true;
}
inline Volume resolve(Text path) {
    if (equal(path, text("/boot/modem_fs1"))) return Volume::Fs1;
    if (equal(path, text("/boot/modem_fs2"))) return Volume::Fs2;
    if (equal(path, text("/boot/modem_fsc"))) return Volume::Fsc;
    if (equal(path, text("/boot/modem_fsg"))) return Volume::Fsg;
    if (equal(path, text("/oem/nvbk/static")) ||
        equal(path, text("/oppo/oem_partion"))) return Volume::Static;
    if (equal(path, text("/oem/nvbk/dynamic"))) return Volume::Dynamic;
    return Volume::Count;
}
inline Volume identify(Text name, Slot slot) {
    if (!name.p || !name.n || name.n > 24) return Volume::Count;
    if (slot != Slot::Shared) {
        if (name.n <= 2 || name.p[name.n - 2] != '_' ||
            name.p[name.n - 1] != (slot == Slot::A ? 'a' : 'b')) return Volume::Count;
        name.n -= 2;
    }
    if (equal(name, text("modemst1"))) return Volume::Fs1;
    if (equal(name, text("modemst2"))) return Volume::Fs2;
    if (equal(name, text("fsc"))) return Volume::Fsc;
    if (equal(name, text("fsg"))) return Volume::Fsg;
    if (equal(name, text("oem_stanvbk"))) return Volume::Static;
    if (equal(name, text("oem_dycnvbk"))) return Volume::Dynamic;
    return Volume::Count;
}
// Only compare local virtual ranges owned by the caller. No address from
// a client packet is converted into a pointer.
inline bool valid(const void *p, size_t n) {
    return p && n && n - 1 <= UINTPTR_MAX - reinterpret_cast<uintptr_t>(p);
}
inline bool overlap(const void *a, size_t n, const void *b, size_t m) {
    const auto x = reinterpret_cast<uintptr_t>(a), y = reinterpret_cast<uintptr_t>(b);
    return x < y ? y - x < n : x - y < m;
}
inline bool internal(const Store &s, const void *p, size_t n) {
    if (overlap(p,n,&s,sizeof s) || overlap(p,n,s.pool,s.limit*kSector)) return true;
    for (const auto &f : s.source)
        if (f.bytes && overlap(p,n,f.bytes,f.sectors*kSector)) return true;
    return false;
}
inline void wipe(uint8_t *p, size_t bytes) {
    auto *v = static_cast<volatile uint8_t *>(p);
    for (size_t i = 0; i < bytes; ++i) v[i] = 0;
}
inline Status authorized(const Store &s, uint32_t node) {
    if (!s.pool) return Status::NotReady;
    return s.node == node ? Status::Ok : Status::WrongNode;
}
inline unsigned lookup(const Store &s, Handle handle) {
    if (handle.generation == s.generation && handle.caller)
        for (unsigned i = 0; i < kVolumes; ++i)
            if (s.source[i].caller == handle.caller) return i;
    return kVolumes;
}
inline unsigned find(const Store &s, unsigned count, uint32_t key) {
    for (unsigned i = 0; i < count; ++i) if (s.keys[i] == key) return i;
    return count;
}
} // namespace detail

// No automatic slot discovery, slot fallback or empty-image provisioning.
inline Status start(Store &s, uint32_t node, Slot active, uint8_t *pool,
                    size_t bytes, unsigned handleLimit) {
    if (s.pool) return Status::Duplicate;
    if (s.generation == UINT32_MAX) return Status::Capacity;
    if (node >= 0xfffffffeu || (active != Slot::A && active != Slot::B && active != Slot::Shared) ||
        !handleLimit || handleLimit > kVolumes || !detail::valid(pool, bytes) ||
        bytes % kSector || bytes > kDirty * kSector) return Status::BadArgument;
    if (detail::overlap(pool,bytes,&s,sizeof s)) return Status::Overlap;
    ++s.generation;
    s.node = node;
    s.active = active;
    s.pool = pool;
    s.limit = unsigned(bytes / kSector);
    s.handleLimit = handleLimit;
    return Status::Ok;
}

// verifiedBytes must be independently attested by the owner. This function
// checks consistency only. Shared labels always require explicit Shared.
inline Status provide(Store &s, Slot slot, Text label, const uint8_t *original,
                      size_t bytes, size_t verifiedBytes) {
    if (!s.pool || s.server) return Status::NotReady;
    if (slot != Slot::Shared && slot != s.active) return Status::WrongSlot;
    const auto id = detail::identify(label, slot);
    if (id == Volume::Count) return Status::Unknown;
    if (s.source[unsigned(id)].bytes) return Status::Duplicate;
    if (!detail::valid(original,bytes) || bytes != verifiedBytes ||
        bytes % kSector || bytes > kMaxImage) return Status::Bounds;
    if (detail::internal(s,original,bytes)) return Status::Overlap;
    s.source[unsigned(id)] = {original,uint32_t(bytes/kSector),0};
    return Status::Ok;
}

// Repeated requests on the same node and logical volume are idempotent,
// including the two spellings for the static OPlus store.
inline Status open(Store &s, uint32_t node, Text path, Handle &out) {
    const Status auth = detail::authorized(s,node);
    if (auth != Status::Ok) return auth;
    if (detail::internal(s,&out,sizeof out)) return Status::Overlap;
    const auto id = detail::resolve(path);
    if (id == Volume::Count) return Status::Unknown;
    auto &f = s.source[unsigned(id)];
    if (!f.bytes) return Status::NotReady;
    if (!f.caller) {
        if (s.openCount >= s.handleLimit || s.lastCaller == UINT32_MAX) return Status::Capacity;
        f.caller = ++s.lastCaller;
        ++s.openCount;
    }
    out = {s.generation,f.caller};
    return Status::Ok;
}

inline Status close(Store &s, uint32_t node, Handle handle) {
    const Status auth = detail::authorized(s,node);
    if (auth != Status::Ok) return auth;
    const auto id = detail::lookup(s,handle);
    if (id == kVolumes) return Status::Stale;
    s.source[id].caller = 0;
    --s.openCount;
    return Status::Ok;
}

namespace detail {
// Preflight all vectors before changing any destination. One request uses
// at most 128 sectors. The dirty sector table is shared across all volumes.
inline Status transfer(Store &s, uint32_t node, Handle handle, const Vector *ops,
                       size_t n, const uint8_t *input, uint8_t *output, size_t bytes) {
    const Status auth = authorized(s,node);
    if (auth != Status::Ok) return auth;
    const auto id = lookup(s,handle);
    if (id == kVolumes) return Status::Stale;
    const auto &source = s.source[id];
    const auto *buffer = input ? input : output;
    if (!n || n > kMaxVectors || !valid(ops,n*sizeof(Vector)) ||
        !valid(buffer,bytes) || (input && output)) return Status::BadArgument;
    if (internal(s,buffer,bytes) || internal(s,ops,n*sizeof(Vector)) ||
        overlap(buffer,bytes,ops,n*sizeof(Vector))) return Status::Overlap;
    unsigned total = 0;
    for (size_t i = 0; i < n; ++i) {
        const auto &v = ops[i];
        if (!v.count || v.sector >= source.sectors || v.count > source.sectors-v.sector ||
            v.bufferOffset > bytes || v.count > (bytes-v.bufferOffset)/kSector)
            return Status::Bounds;
        if (v.count > kMaxTransfer-total) return Status::Capacity;
        total += v.count;
        // Reject ambiguous overlapping writes and aliased read destinations.
        for (size_t j = 0; j < i; ++j) {
            const auto &w = ops[j];
            if (input ? (v.sector < w.sector+w.count && w.sector < v.sector+v.count) :
                (v.bufferOffset < w.bufferOffset + w.count*kSector &&
                 w.bufferOffset < v.bufferOffset + v.count*kSector)) return Status::Overlap;
        }
    }
    const auto key = [id](uint32_t sector) { return (uint32_t(id) << 24) | sector; };
    if (input) {
        // Count first so an exhausted pool cannot partially modify a sector.
        unsigned needed = 0;
        for (size_t i = 0; i < n; ++i)
            for (uint32_t j = 0; j < ops[i].count; ++j)
                if (find(s,s.used,key(ops[i].sector+j)) == s.used) ++needed;
        if (needed > s.limit-s.used) return Status::Capacity;
    }
    for (size_t i = 0; i < n; ++i) {
        for (uint32_t j = 0; j < ops[i].count; ++j) {
            const auto sector = ops[i].sector+j;
            const size_t offset = ops[i].bufferOffset + j*kSector;
            const auto index = find(s,s.used,key(sector));
            if (input) {
                if (index == s.used) s.keys[s.used++] = key(sector);
                __builtin_memcpy(s.pool + index*kSector,input+offset,kSector);
            } else {
                const uint8_t *data = index == s.used ? source.bytes + sector*kSector :
                                                      s.pool + index*kSector;
                __builtin_memcpy(output+offset,data,kSector);
            }
        }
    }
    return Status::Ok;
}
} // namespace detail

inline Status read(Store &s, uint32_t node, Handle h, const Vector *ops,
                   size_t n, uint8_t *buffer, size_t bytes) {
    return detail::transfer(s,node,h,ops,n,nullptr,buffer,bytes);
}
inline Status write(Store &s, uint32_t node, Handle h, const Vector *ops,
                    size_t n, const uint8_t *buffer, size_t bytes) {
    return detail::transfer(s,node,h,ops,n,buffer,nullptr,bytes);
}
inline Status sync(const Store &s, uint32_t node, Handle h) {
    const Status auth = detail::authorized(s,node);
    if (auth != Status::Ok) return auth;
    return detail::lookup(s,h) == kVolumes ? Status::Stale : Status::VolatileOnly;
}

// Release all live bindings and wipe written sectors on SSR or disconnect.
// Never reset generation or recycle caller IDs during this Store's lifetime.
inline void shutdown(Store &s) {
    if (s.pool) detail::wipe(s.pool,s.used*kSector);
    for (auto &f : s.source) f = {};
    for (unsigned i = 0; i < s.used; ++i) s.keys[i] = 0;
    s.used = s.limit = s.openCount = s.handleLimit = s.node = 0;
    s.server = nullptr;
    s.pool = nullptr;
    s.active = Slot::Shared;
}
} // namespace plrrmtfs
