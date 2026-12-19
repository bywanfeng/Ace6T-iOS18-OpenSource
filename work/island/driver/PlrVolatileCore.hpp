// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "PlrVolatileInput.hpp"
#include "SparseDisk.h"
#include "verified_root.h"

namespace plrdata {

// Payload pages only. The PLR110 firmware still reserves 256 MiB of scratch.
constexpr size_t bootWriteLimit=1024*MiB;
static_assert(bootWriteLimit<=logical && bootWriteLimit%group==0);

enum class Status { Ok, Offline, BadArgument, Identity, NoSpace, NoMemory, ShortCopy };

inline bool range(const void *p, size_t n) {
    return p && n && (uintptr_t)p <= UINTPTR_MAX - n;
}
inline bool overlap(const void *a, size_t an, const void *b, size_t bn) {
    return (uintptr_t)a < (uintptr_t)b + bn && (uintptr_t)b < (uintptr_t)a + an;
}
inline bool arena(const plr_data_range &r) {
    return range(r.p,r.n) && !(((uintptr_t)r.p | r.n) & (group-1));
}
inline bool valid(const plr_volatile_input &s) {
    if (s.seedBytes != packedBytes || !range(s.seed,s.seedBytes) ||
        !arena(s.table) || s.table.n != tableBytes(s.limit,s.pool) ||
        overlap(&s,sizeof(s),s.table.p,s.table.n) ||
        overlap(s.seed,s.seedBytes,s.table.p,s.table.n)) return false;
    if (s.pool == PlrDataPool::Lazy16KiB) return s.count == 0;
    if (!s.count || s.count > 64) return false;
    size_t left = capacity(s.limit);
    for (unsigned i=0; i<s.count; ++i) {
        const auto &p = s.pieces[i];
        if (!arena(p) || p.n > 256*MiB || p.n > left ||
            overlap(p.p,p.n,&s,sizeof(s)) ||
            overlap(p.p,p.n,s.table.p,s.table.n) ||
            overlap(p.p,p.n,s.seed,s.seedBytes)) return false;
        for (unsigned j=0; j<i; ++j)
            if (overlap(p.p,p.n,s.pieces[j].p,s.pieces[j].n)) return false;
        left -= p.n;
    }
    return !left;
}

inline bool same(const uint8_t *a, const uint8_t *b, size_t len) {
    for (size_t i=0; i<len; ++i) if (a[i] != b[i]) return false;
    return true;
}

// Exact packed hash covers the whole disk representation, including all holes.
// Separately check the APFS records against the UUID used to select IOMedia.
inline bool identity(const plr_volatile_input &s, const vr_crypto &crypto) {
    uint8_t digest[32] = {};
    uint64_t bytes = 0;
    if (!crypto.sha256 || !crypto.sha256(s.seed,s.seedBytes,digest) ||
        !same(digest,expectedSHA,32) || !ramPackedLayout(s.seed,s.seedBytes,&bytes) ||
        bytes != logical) return false;
    const auto *p = s.seed;
    const uint64_t count = ramU64(p+24);
    if (!count || ramU64(p+32) != 0) return false;
    const auto *cursor = p + 32 + count*16;
    if (memcmp(cursor+32,"NXSB",4) || ramU32(cursor+36)!=page ||
        ramU64(cursor+40)!=logical/page) return false;
    unsigned apsb=0;
    for (uint64_t i=0; i<count; ++i) {
        uint64_t len = ramU64(p+40+i*16);
        for (uint64_t j=0; j<len; j+=page,cursor+=page) {
            if (memcmp(cursor+32,"APSB",4)) continue;
            if (!same(cursor+240,expectedUUID,16) || memcmp(cursor+704,"Data",5) ||
                cursor[964] || cursor[965]) return false;
            ++apsb;
        }
    }
    return apsb == 3;
}

// Alloc only supplies 16 KiB data slabs in explicitly enabled lazy modes.
// Externally supplied scratch mappings are not owned by Alloc. One IOLock
// serializes calls. No completion runs under that lock.
template<class Alloc>
class Disk {
    RamSparseDisk disk{};
    plr_volatile_input spec{};
    plr_volatile_stats stats{};
    uint8_t **slabs=nullptr;
    size_t groups=0, pinnedGroups=0, used=0, pieceOffset=0;
    unsigned piece=0;
    bool ready=false;

    void shrink(size_t n) {
        while (groups>n) {
            auto *ptr=slabs[--groups];
            memset(ptr,0,group);
            if (groups>=pinnedGroups) Alloc::drop(ptr);
            slabs[groups]=nullptr;
        }
    }
    // Reserve every missing page before handing the first byte to the caller.
    // A failed growth releases this request's new slabs in reverse order.
    Status reserve(size_t bytes) {
        if (bytes > stats.cap-used) return Status::NoSpace;
        if (slabs) {
            size_t old=groups, need=(used+bytes+group-1)/group;
            while (groups<need) {
                auto *p=Alloc::take();
                if (!p) {
                    shrink(old);
                    return Status::NoMemory;
                }
                slabs[groups++]=p;
            }
            stats.poolBytes=groups*group;
        }
        return Status::Ok;
    }
    uint8_t *allocate() {
        if (used>=stats.poolBytes) return nullptr;
        uint8_t *dest;
        if (slabs) dest=slabs[used/group]+used%group;
        else {
            const auto &part=spec.pieces[piece];
            dest=part.p+pieceOffset;
            pieceOffset+=page;
            if (pieceOffset==part.n) { ++piece; pieceOffset=0; }
        }
        used+=page;
        memset(dest,0,page);
        return dest;
    }
    struct Import {
        Disk &owner;
        uint8_t *allocate() { return owner.allocate(); }
    };
    template<class Buffer> struct IO {
        Disk &owner;
        Buffer &buf;
        uint8_t *allocate() { return owner.allocate(); }
        uint64_t read(uint64_t pos,void *p,uint64_t n) { return buf.readBytes(pos,p,n); }
        uint64_t copy(uint64_t pos,const void *p,uint64_t n) { return buf.writeBytes(pos,p,n); }
    };

public:
    Disk() = default;
    Disk(const Disk &)=delete;
    Disk &operator=(const Disk &)=delete;
    Status open(const plr_volatile_input &in,const vr_crypto &crypto,size_t growTo=0) {
        if (disk.pages || !valid(in) || overlap(this,sizeof(*this),in.table.p,in.table.n))
            return Status::BadArgument;
        if (growTo && (in.pool!=PlrDataPool::Reserved || in.count!=1 ||
            in.limit!=PlrDataLimit::Sparse256MiB ||
            (growTo!=capacity(PlrDataLimit::Sparse512MiB) && growTo!=bootWriteLimit)))
            return Status::BadArgument;
        for (unsigned i=0; i<in.count; ++i)
            if (overlap(this,sizeof(*this),in.pieces[i].p,in.pieces[i].n)) return Status::BadArgument;
        if (!identity(in,crypto)) return Status::Identity;
        spec=in;
        memset(spec.table.p,0,spec.table.n);
        disk.pages=reinterpret_cast<uint8_t **>(spec.table.p);
        disk.bytes=logical;
        stats.logical=logical;
        stats.cap=growTo ? growTo : capacity(spec.limit);
        stats.tableBytes=spec.table.n;
        if (growTo) {
            // Size the index for the full cap before filling the pinned prefix.
            // At 1 GiB this is 65,536 pointers in 512 KiB of reserved scratch.
            const size_t indexBytes=growTo/group*sizeof(uint8_t*);
            static_assert((bootWriteLimit/group*sizeof(uint8_t*))%group==0 &&
                          bootWriteLimit/group*sizeof(uint8_t*)<capacity(PlrDataLimit::Sparse256MiB));
            auto *base=spec.pieces[0].p;
            slabs=reinterpret_cast<uint8_t **>(base);
            memset(base,0,indexBytes);
            stats.tableBytes+=indexBytes;
            for (size_t at=indexBytes;at<spec.pieces[0].n;at+=group)
                slabs[groups++]=base+at;
            pinnedGroups=groups;
        } else if (spec.pool==PlrDataPool::Lazy16KiB)
            slabs=disk.pages+logical/page;
        else
            stats.poolBytes=stats.cap;
        Status s=reserve(nonzero*page);
        if (s!=Status::Ok) { close(); return s; }
        Import ops{*this};
        if (!ramSparseImport(disk,spec.seed,spec.seedBytes,ops) ||
            disk.resident!=nonzero*page || disk.resident!=used) {
            close();
            return Status::Identity;
        }
        stats.usedBytes=used;
        ready=true;
        return Status::Ok;
    }
    void close() {
        if (slabs) shrink(0);
        else if (disk.pages) {
            size_t left=used;
            for (unsigned i=0; left && i<spec.count; ++i) {
                size_t n=spec.pieces[i].n;
                if (n>left) n=left;
                memset(spec.pieces[i].p,0,n);
                left-=n;
            }
        }
        if (disk.pages) memset(spec.table.p,0,spec.table.n);
        ready=false;
        slabs=nullptr;
        used=groups=pinnedGroups=pieceOffset=piece=0;
        disk={}; spec={}; stats={};
    }
    bool matches(const uint8_t uuid[16]) const {
        return ready && uuid && same(uuid,expectedUUID,16);
    }
    plr_volatile_stats snapshot() const { return stats; }
    template<class Lock,class Buffer,class Complete>
    Status submit(Lock &lock,const bool &online,Buffer &buf,bool input,bool output,
                  uint64_t block,uint64_t count,uint64_t capacityBytes,Complete complete) {
        constexpr uint64_t blocks=logical/sector;
        if (input==output || !count || block>=blocks || count>blocks-block ||
            capacityBytes<count*sector) return Status::BadArgument;
        lock.lock();
        if (!ready || !online) { lock.unlock(); return Status::Offline; }
        const uint64_t at=block*sector, n=count*sector;
        if (output) {
            size_t need=0;
            for (uint64_t i=at/page; i<=(at+n-1)/page; ++i) {
                if (!disk.pages[i]) need+=page;
            }
            Status status=reserve(need);
            if (status!=Status::Ok) {
                if (status==Status::NoSpace) ++stats.spaceRefusals;
                else ++stats.allocRefusals;
                lock.unlock();
                return status;
            }
        }
        IO<Buffer> op{*this,buf};
        bool oom=false;
        uint64_t done=ramSparseIO(disk,output,at,n,op,oom);
        stats.usedBytes=used;
        if (output) ++stats.writeOps;
        else ++stats.readOps;
        if (done!=n) ++stats.shortCopies;
        lock.unlock();
        complete(done==n ? Status::Ok : Status::ShortCopy,done);
        return Status::Ok;
    }
};
}
