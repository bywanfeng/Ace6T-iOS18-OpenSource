// SPDX-License-Identifier: BSD-2-Clause-Patent
// One serialized RMTFS v1 peer, no implicit volumes, allocation or mapping.
// The owner attests the lease and maintains its lifetime and coherency.
#pragma once
#include "PlrRmtfsRam.hpp"

namespace plrrmtfs {
constexpr uint32_t kService = 14, kInstance = 1, kPort = 0x102;
constexpr size_t kLeaseBytes = 4u * 1024u * 1024u;
constexpr size_t kReplyBytes = 25;
enum LeasePermission : uint32_t {
    Dedicated = 1, SharedWithPeer = 2, Coherent = 4, Sanitized = 8,
    ServeRead = 16,   // CPU writes to window, peer reads
    ServeWrite = 32   // CPU reads window, peer writes, storage is RAM only
};
struct Lease {
    uint8_t *mapped;               // existing, borrowed, CPU-accessible window
    uint64_t bus;                  // peer-visible address, never cast to a pointer
    size_t bytes;
    uint32_t node, generation, permissions;
};

// Local-only receipt. Delivery to the TX queue and consumption of the shared
// bytes are different events. This object is never part of a QMI packet.
class QmiServer;
struct ReadReceipt {
    const QmiServer *issuer;
    uint64_t serial;
    uint32_t generation, node, port, caller;
    uint16_t transaction;
};

class QmiServer {
    template<class> friend class QrtrService;
    // Keep vectors and decoded metadata off the kernel stack.
    struct Field { const uint8_t *p; size_t n; };
    struct Grant { uint32_t offset, bytes, ownerPort, reserved; bool error; };
    struct Value { uint64_t value; unsigned bytes; };
    struct Range { uint16_t first, end; }; // sector offsets within one grant
    static_assert(kLeaseBytes/kSector <= UINT16_MAX, "RMTFS sector index");
    static constexpr unsigned kReads=8;
    struct Hold {
        ReadReceipt receipt;
        Range ranges[kMaxVectors];
        unsigned count;
        bool submitted;
    };
    Hold holds[kReads]{};
    uint64_t serial{}; // never recycled across rebinds on this server
    const void *adapter{};
    uint32_t frontier{};
    Store *store{};
    Lease lease{};
    Grant grants[kVolumes]{};
    Vector vectors[kMaxVectors]{};

    static uint16_t get16(const uint8_t *p) {
        return uint16_t(p[0]) | uint16_t(uint16_t(p[1]) << 8);
    }
    static uint32_t get32(const uint8_t *p) {
        return get16(p) | (uint32_t(get16(p + 2)) << 16);
    }
    static void put(uint8_t *p, uint64_t n, unsigned bytes) {
        for (unsigned i = 0; i < bytes; ++i) p[i] = uint8_t(n >> (8 * i));
    }
    bool privateRange(const uint8_t *p, size_t n) const {
        return detail::valid(p,n) && !detail::internal(*store,p,n) &&
               !detail::overlap(p,n,this,sizeof *this) &&
               !detail::overlap(p,n,lease.mapped,lease.bytes);
    }
    // Decode the entire TLV stream. Only the specified set, each exactly once.
    static bool fields(const uint8_t *p, size_t n, Field *v, unsigned count) {
        unsigned mask = 0;
        while (n) {
            if (n < 3) return false;
            const unsigned tag = p[0], size = get16(p+1);
            if (!tag || tag > count || !size || size > n-3 || (mask & (1u << tag))) return false;
            mask |= 1u << tag;
            v[tag-1] = {p+3,size};
            n -= 3+size;
            p += 3+size;
        }
        return mask == (2u << count)-2;
    }
    static uint32_t rounded(uint32_t bytes) {
        return uint32_t((bytes+kSector-1)/kSector*kSector);
    }
    bool held(uint32_t caller) const {
        for (const auto &h:holds) if (h.count && h.receipt.caller==caller) return true;
        return false;
    }
    Status allocate(Grant &g, uint32_t caller, uint32_t size, Value &extra) {
        if (!size || size>lease.bytes) return Status::Bounds;
        if (held(caller)) return Status::Overlap;
        // The same client can reopen the same volume after an explicit
        // close with no outstanding reads. An ALLOC is still required.
        // A disconnected client's bytes cannot be reassigned in this lease.
        const uint32_t base=g.reserved ? g.offset : frontier;
        if (size<g.bytes) return Status::Overlap;
        if (rounded(size)>g.reserved) {
            if (g.reserved && base+g.reserved!=frontier) return Status::Overlap;
            if (rounded(size)>lease.bytes-base) return Status::Capacity;
            g.offset=base;
            g.reserved=rounded(size);
            frontier=base+g.reserved;
        }
        g.bytes=size;
        extra={lease.bus+base,8};
        return Status::Ok;
    }
    static Range range(const Vector &v) {
        const size_t first=v.bufferOffset/kSector;
        return {uint16_t(first),uint16_t(first+v.count)};
    }
    Status io(const Field *v, Handle handle, const Grant &grant, uint16_t tx, uint8_t &slot) {
        if (v[1].n != 1 || *v[1].p > 1 || v[3].n != 1 || *v[3].p > 1)
            return Status::BadArgument;
        const bool writing = *v[1].p != 0;
        const unsigned count = *v[2].p;
        if (!count || count > kMaxVectors || v[2].n != 1 + count*12)
            return Status::BadArgument;
        const uint32_t bytes=grant.bytes;
        if (!bytes || !(lease.permissions & (writing ? ServeWrite : ServeRead)))
            return Status::NotReady;
        if (*v[3].p) return Status::VolatileOnly; // never acknowledge durable sync
        for (unsigned i = 0; i < count; ++i) {
            const uint8_t *p = v[2].p + 1 + 12*i;
            const uint64_t address = get32(p+4);
            const uint32_t sectors = get32(p+8);
            const uint64_t base=lease.bus+grant.offset;
            if (address < base || !sectors) return Status::Bounds;
            const uint64_t offset = address - base;
            if (offset >= bytes || offset % kSector || sectors > (bytes-offset)/kSector)
                return Status::Bounds;
            vectors[i] = {get32(p),sectors,size_t(offset)};
        }
        // No mutation before ALL conflicts and read bookkeeping capacity are
        // checked. The RAM layer separately preflights vectors and COW space.
        unsigned freeSlot=kReads;
        for (unsigned i=0;i<kReads;++i) {
            const auto &h=holds[i];
            if (!h.count) { freeSlot=i; continue; }
            if (h.receipt.caller!=handle.caller) continue; // disjoint grants
            if (!writing && h.receipt.transaction==tx) return Status::Duplicate;
            for (unsigned j=0;j<count;++j) {
                const auto r=range(vectors[j]);
                for (unsigned k=0;k<h.count;++k)
                    if (r.first<h.ranges[k].end && h.ranges[k].first<r.end)
                        return Status::Overlap;
            }
        }
        uint8_t *buffer=lease.mapped+grant.offset;
        // WRITE consumes its source before returning, including under TX
        // backpressure. Nothing queued subsequently reads that source.
        if (writing) return write(*store,lease.node,handle,vectors,count,buffer,bytes);
        if (freeSlot==kReads || serial==UINT64_MAX) return Status::Capacity;
        const auto result=read(*store,lease.node,handle,vectors,count,buffer,bytes);
        if (result!=Status::Ok) return result;
        auto &h=holds[freeSlot];
        h.receipt={this,++serial,handle.generation,lease.node,grant.ownerPort,handle.caller,tx};
        for (unsigned i=0;i<count;++i) h.ranges[i]=range(vectors[i]);
        h.count=count;
        slot=uint8_t(freeSlot+1);
        return Status::Ok;
    }
    Status dispatch(uint32_t port, uint16_t tx, uint16_t message, const uint8_t *p, size_t n,
                    Value &extra, uint8_t &slot) {
        Field v[4]{};
        if (message < 1 || message > 5) return Status::Unknown;
        if (!fields(p,n,v,message == 3 ? 4u : message == 4 ? 2u : 1u))
            return Status::BadArgument;
        if (message == 1) {
            size_t len = v[0].n;
            if (len > 256) return Status::BadArgument;
            if (!v[0].p[len-1]) --len; // optional single wire terminator
            if (!len) return Status::BadArgument;
            for (size_t i = 0; i < len; ++i) if (!v[0].p[i]) return Status::BadArgument;
            const Text name{reinterpret_cast<const char *>(v[0].p),len};
            const unsigned id = unsigned(detail::resolve(name));
            if (id == kVolumes) return Status::Unknown;
            if (store->source[id].caller && grants[id].ownerPort != port) return Status::Stale;
            Handle h{};
            const auto st = open(*store,lease.node,name,h);
            if (st == Status::Ok) {
                if (grants[id].ownerPort!=port) grants[id]={};
                grants[id].ownerPort = port;
                extra = {h.caller,4};
            }
            return st;
        }
        if (v[0].n != 4) return Status::BadArgument;
        const Handle h{lease.generation,get32(v[0].p)};
        const unsigned id = detail::lookup(*store,h);
        if (id == kVolumes || grants[id].ownerPort != port) return Status::Stale;
        auto &grant = grants[id];
        if (message == 2) {
            if (held(h.caller)) return Status::Overlap;
            const auto st = close(*store,lease.node,h);
            if (st == Status::Ok) {
                grant.bytes=0;
                grant.error=false;
            }
            return st;
        }
        if (message == 4) {
            if (v[1].n != 4) return Status::BadArgument;
            return allocate(grant,h.caller,get32(v[1].p),extra);
        }
        if (message == 5) {
            extra = {uint64_t(grant.error),1};
            return Status::Ok;
        }
        const auto st = io(v,h,grant,tx,slot);
        grant.error = st != Status::Ok;
        return st;
    }
public:
    QmiServer() = default;
    QmiServer(const QmiServer &) = delete;
    QmiServer &operator=(const QmiServer &) = delete;

    Status bind(Store &s, const Lease &window) {
        if (store || s.server) return Status::Duplicate;
        if (!s.pool || s.openCount) return Status::NotReady;
        if (window.node != s.node) return Status::WrongNode;
        if (!window.generation || window.generation != s.generation) return Status::Stale;
        constexpr unsigned required = Dedicated | SharedWithPeer | Coherent | Sanitized;
        constexpr unsigned access = ServeRead | ServeWrite;
        if ((window.permissions & required) != required || !(window.permissions & access) ||
            (window.permissions & ~(required | access))) return Status::NotReady;
        if (window.bytes != kLeaseBytes || !window.bus || (window.bus & 4095) ||
            window.bus > (uint64_t(1) << 32) - kLeaseBytes ||
            !detail::valid(window.mapped,window.bytes)) return Status::Bounds;
        if (detail::internal(s,window.mapped,window.bytes) || detail::internal(s,this,sizeof *this) ||
            detail::overlap(window.mapped,window.bytes,this,sizeof *this))
            return Status::Overlap;
        lease = window;
        store = &s;
        s.server=this;
        return Status::Ok;
    }
    uint32_t generation() const { return lease.generation; }
    uint32_t node() const { return lease.node; }
    bool bound() const {
        return store && store->server==this && store->pool &&
               store->generation == generation() && store->node == node();
    }
    bool ready() const {
        if (!bound()) return false;
        for (const auto &s : store->source) if (s.bytes) return true;
        return false;
    }
    // Only the serialized local owner can obtain a token after a successful
    // send. Token issuance does not imply that the peer consumed the window.
    bool readReceipt(uint32_t peer, uint32_t port, Handle handle, uint16_t tx,
                     ReadReceipt &out) const {
        if (!adapter || !bound() || peer!=node() || handle.generation!=generation() ||
            !privateRange(reinterpret_cast<const uint8_t *>(&out),sizeof out)) return false;
        for (const auto &h:holds) {
            const auto &r=h.receipt;
            if (h.submitted && r.port==port && r.caller==handle.caller && r.transaction==tx) {
                out=r;
                return true;
            }
        }
        return false;
    }
    // Call ONLY after independent, per-request evidence that the peer has
    // consumed these sectors. No incoming QMI/QRTR event invokes this API.
    bool peerConsumed(const ReadReceipt &r) {
        if (!adapter || !bound() || !privateRange(reinterpret_cast<const uint8_t *>(&r),sizeof r) ||
            r.issuer!=this || r.generation!=generation() || r.node!=node()) return false;
        for (auto &h:holds) {
            const auto &t=h.receipt;
            if (h.submitted && t.serial==r.serial && t.port==r.port && t.caller==r.caller &&
                t.transaction==r.transaction) {
                h={};
                return true;
            }
        }
        return false;
    }
    // Standalone decoder has no transport completion signal. Its successful
    // reads remain pinned until teardown.
    size_t answer(uint32_t peer, uint32_t observedGeneration, const uint8_t *p,
                  size_t n, uint8_t *out, size_t cap, uint32_t port = 0) {
        uint8_t slot=0;
        return adapter ? 0 : prepare(peer,observedGeneration,p,n,out,cap,port,slot);
    }
private:
    void clientGone(uint32_t peer, uint32_t port) {
        if (!bound() || peer != node() || !port) return;
        // No descriptor for this port will be sent again. Retire its entire
        // grant permanently for this lease, even if any reply was in flight.
        for (auto &h:holds) if (h.count && h.receipt.port==port) h={};
        for (unsigned i = 0; i < kVolumes; ++i) if (grants[i].ownerPort == port) {
            const Handle h{generation(),store->source[i].caller};
            (void)close(*store,node(),h);
            grants[i] = {};
        }
    }
    // Consume exactly one complete QMI request. The QRTR owner has already
    // verified remote node, ports, service and generation at ingress.
    size_t prepare(uint32_t peer, uint32_t observedGeneration, const uint8_t *p,
                   size_t n, uint8_t *out, size_t cap, uint32_t port, uint8_t &slot) {
        slot=0;
        if (!bound() || peer != node() || observedGeneration != generation() ||
            n < 7 || n > 4096 || cap < kReplyBytes || !privateRange(p,n) ||
            !privateRange(out,kReplyBytes) || detail::overlap(p,n,out,kReplyBytes) ||
            p[0] || get16(p+5) != n-7) return 0;
        Value extra{};
        const auto status = dispatch(port,get16(p+1),get16(p+3),p+7,n-7,extra,slot);
        const unsigned error = status == Status::Ok ? 0 :
            status == Status::BadArgument || status == Status::Bounds ? 2 : 1;
        const unsigned size = 14 + (extra.bytes ? 3 + extra.bytes : 0);
        out[0] = 2;
        put(out+1,get16(p+1),2);
        put(out+3,get16(p+3),2);
        put(out+5,size-7,2);
        out[7] = 2;
        put(out+8,4,2);
        put(out+10,error != 0,2);
        put(out+12,error,2);
        if (extra.bytes) {
            out[14] = 0x10;
            put(out+15,extra.bytes,2);
            put(out+17,extra.value,extra.bytes);
        }
        return size;
    }
public:
    // Caller must revoke access and sanitize the external window separately.
    // Never touch possibly quarantined memory during teardown.
    void shutdown() {
        if (bound()) plrrmtfs::shutdown(*store);
        store = nullptr;
        adapter = nullptr;
        frontier = 0;
        lease = {};
        for (auto &g : grants) g = {};
        for (auto &v : vectors) v = {};
        for (auto &h : holds) h = {};
    }
};
static_assert(sizeof(QmiServer) <= 2304, "bounded off-stack RMTFS decoder and read receipts");
} // namespace plrrmtfs
