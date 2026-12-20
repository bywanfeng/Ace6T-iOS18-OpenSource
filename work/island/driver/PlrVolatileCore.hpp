// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "PlrVolatileInput.hpp"
#include "SparseDisk.h"
#include "verified_root.h"

namespace plrdata {

// Payload pages only. The PLR110 firmware still reserves 256 MiB of scratch.
constexpr size_t bootWriteLimit=1024*MiB;
static_assert(bootWriteLimit<=logical && bootWriteLimit%group==0);
// The live device advertises this transfer limit to IOBlockStorageDriver.
// Staging a descriptor before committing it prevents a short input copy from
// destroying a previously valid APFS page. No staging bytes leave this disk.
constexpr size_t maxWrite=MiB;
struct ReclaimStats {
    uint64_t unmaps, pagesTrimmed, zeroPages, freePages;
    uint64_t pinnedBytes, idleBytes, pendingBytes, returnedBytes, splitTrim, splitZero;
};
// Work performed by one low-priority timer invocation. No disk payload.
struct PackStats {
    unsigned scanned=0, moved=0, dropped=0, busy=0;
};

enum class Status { Ok, Offline, BadArgument, Identity, NoSpace, NoMemory, ShortCopy };

// Captured under the I/O gate before any other request can change the pool.
// No user bytes or physical addresses. Retain the earliest of each class.
struct Refusal {
    uint64_t us, serial, block, blocks, usedKiB, poolKiB, freePages;
    unsigned write, cause;
};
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
    // Storage for slab bookkeeping and one transaction lives in the pinned
    // prefix, separate from both published pages and the immutable seed.
    uint8_t *stage=nullptr;
    ReclaimStats recycled{};
    uint64_t opSerial=0;
    Refusal first[3]{};
    void remember(Status status, bool write, uint64_t block, uint64_t count, uint64_t us) {
        unsigned slot=status==Status::NoSpace ? 0u : status==Status::NoMemory ? 1u : 2u;
        if (!first[slot].cause)
            first[slot]={us,opSerial,block,count,stats.usedBytes>>10,stats.poolBytes>>10,
                         recycled.freePages,unsigned(write),slot+3u};
    }
    size_t prefixBytes=0;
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
    // Import and non-recycling configurations use the original linear layout.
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
    // Live mappings point directly at their bytes. Track the owning slab by
    // logical page instead of assuming any alignment of IOMallocData results.
    // A group is in exactly one list unless all four pages are live. A fully
    // empty dynamic group has no references through disk.pages and can leave
    // the pool without moving a single live byte.
    static_assert(group==4*page && bootWriteLimit/group<=65536);
    enum List : unsigned { PinnedPart, PinnedEmpty, DynamicOne, DynamicTwo, DynamicThree, DynamicEmpty, Vacant, Full };
    static constexpr uint32_t endId=65536;
    struct State {
        uint32_t prev, next;
        unsigned busy, seen;
    };
    static_assert(sizeof(State)==16);
    uint16_t *owner=nullptr;
    State *state=nullptr;
    uint32_t heads[Full]={};
    size_t idle=0;
    size_t scanAt=0;
    uint64_t packIssued=0, packDone=0;
    static constexpr size_t maxGroups=(maxWrite/page+1+3)/4;
    struct Batch {
        uint8_t *p[maxGroups];
        size_t n=0;
    };
    List kind(uint32_t g) const {
        if (!slabs[g]) return Vacant;
        unsigned mask=state[g].busy;
        if (mask==15u) return Full;
        if (g<pinnedGroups) return mask ? PinnedPart : PinnedEmpty;
        if (!mask) return DynamicEmpty;
        const unsigned n=unsigned(__builtin_popcount(mask));
        return n==3 ? DynamicThree : n==2 ? DynamicTwo : DynamicOne;
    }
    void link(uint32_t g) {
        List l=kind(g);
        if (l==Full) return;
        auto &s=state[g];
        s.prev=endId;
        s.next=heads[l];
        if (s.next!=endId) state[s.next].prev=g;
        heads[l]=g;
        if (l==DynamicEmpty) ++idle;
    }
    void unlinkGroup(uint32_t g) {
        List l=kind(g);
        if (l==Full) return;
        auto &s=state[g];
        if (s.prev==endId) heads[l]=s.next;
        else state[s.prev].next=s.next;
        if (s.next!=endId) state[s.next].prev=s.prev;
        if (l==DynamicEmpty) --idle;
    }
    void initializePool() {
        // The immutable import provisions only the contiguous pinned prefix.
        for (auto &head:heads) head=endId;
        for (size_t i=0;i<logical/page;++i) {
            if (!disk.pages[i]) continue;
            size_t offset=size_t(disk.pages[i]-slabs[0]);
            uint16_t g=uint16_t(offset/group);
            owner[i]=g;
            state[g].busy|=1u<<((offset%group)/page);
            state[g].seen=state[g].busy;
        }
        for (size_t i=stats.cap/group;i;--i) link(uint32_t(i-1));
        recycled.pinnedBytes=pinnedGroups*group;
    }
    void place(size_t i,uint32_t g,const uint8_t *old) {
        unlinkGroup(g);
        auto &s=state[g];
        unsigned freeMask=(~s.busy)&15u;
        unsigned reuse=freeMask&s.seen;
        unsigned slot=unsigned(__builtin_ctz(reuse ? reuse : freeMask));
        if (reuse) --recycled.freePages;
        s.busy|=1u<<slot;
        s.seen|=1u<<slot;
        owner[i]=uint16_t(g);
        disk.pages[i]=slabs[g]+slot*page;
        if (old) memcpy(disk.pages[i],old,page);
        else memset(disk.pages[i],0,page);
        link(g);
    }
    void vacate(uint32_t g,uint8_t *p) {
        unsigned slot=unsigned(size_t(p-slabs[g])/page);
        unlinkGroup(g);
        memset(p,0,page);
        state[g].busy&=~(1u<<slot);
        ++recycled.freePages;
        link(g);
    }
    uint32_t pinnedSlot() const {
        return heads[PinnedPart]!=endId ? heads[PinnedPart] : heads[PinnedEmpty];
    }
    // Avoid hiding dense destinations behind the last partially vacated
    // group. Three fixed probes, regardless of the logical scan order.
    uint32_t dynamicSlot(uint32_t avoid=endId) const {
        for (unsigned k=DynamicThree;k>=DynamicOne;--k) {
            uint32_t g=heads[k];
            if (g==endId) continue;
            if (g==avoid) g=state[g].next;
            if (g!=endId) return g;
        }
        return endId;
    }
    void mapPage(size_t i) {
        uint32_t g=pinnedSlot();
        if (g==endId) g=dynamicSlot();
        if (g==endId) g=heads[DynamicEmpty];
        // The commit preflight guarantees a free slot.
        place(i,g,nullptr);
        disk.resident+=page;
    }
    void releasePage(size_t i) {
        vacate(owner[i],disk.pages[i]);
        disk.pages[i]=nullptr;
        owner[i]=0;
        disk.resident-=page;
    }
    // A page pointer never leaves the I/O gate. All descriptors are copied,
    // and provision() drops the lock only before reading their contents.
    bool packPage(size_t i) {
        uint8_t *p=disk.pages[i];
        if (!p || owner[i]<pinnedGroups) return false;
        const uint32_t src=owner[i];
        uint32_t dst=pinnedSlot();
        if (dst==endId) {
            if (state[src].busy==15u) return false;
            dst=dynamicSlot(src);
            // Never spread live data into a less populated dynamic group.
            // Every move either fills a pinned slot or strictly increases
            // the sum of squares of the dynamic group occupancy counts.
            if (dst==endId ||
                __builtin_popcount(state[dst].busy)<__builtin_popcount(state[src].busy))
                return false;
        }
        place(i,dst,p);
        vacate(src,p);
        return true;
    }
    uint8_t *detachEmpty() {
        uint32_t g=heads[DynamicEmpty];
        unlinkGroup(g);
        auto *p=slabs[g];
        slabs[g]=nullptr;
        recycled.freePages-=unsigned(__builtin_popcount(state[g].seen));
        state[g].seen=0;
        link(g);
        --groups;
        return p;
    }
    // Growth is performed before copying the descriptor. Count every absent
    // target page as nonzero for this upper bound only. Recheck after each
    // unlock: another request may have mapped, trimmed or released storage.
    // Each retry acquires at least one extra group, up to 65 in total.
    template<class Lock>
    void provision(Lock &lock,const bool &online,size_t at,size_t n,Batch &batch) {
        while (online && ready && stats.poolBytes<stats.cap) {
            const size_t freeBytes=stats.poolBytes-disk.resident;
            if (freeBytes>=n+page) return;
            size_t need=0;
            for (size_t i=at/page;i<=(at+n-1)/page;++i)
                if (!disk.pages[i]) need+=page;
            if (need<=freeBytes) return;
            need-=freeBytes;
            if (need>stats.cap-stats.poolBytes) need=stats.cap-stats.poolBytes;
            size_t want=(need+group-1)/group;
            if (batch.n>=want) return;
            lock.unlock();
            while (batch.n<want) {
                auto *p=Alloc::take();
                if (!p) break;
                batch.p[batch.n++]=p;
            }
            lock.lock();
            if (batch.n<want) return; // commit checks the exact, final demand
        }
    }
    // Keep a 2–4 MiB warm reserve during churn near the growth boundary.
    // With ample pinned headroom (or an empty disk), return all empty groups.
    // Only initially eligible groups are budgeted. Never wait for the heap
    // with the I/O gate held. Recheck the current list after each free batch.
    template<class Lock> void finish(Lock &lock,Batch &batch) {
        constexpr size_t low=2*MiB/group, high=4*MiB/group;
        size_t budget=idle;
        const bool drain=idle>=high;
        do {
            size_t retired=0;
            size_t keep=disk.resident+high*group<=recycled.pinnedBytes ? 0 :
                        (drain ? low : idle);
            while (budget && idle>keep && batch.n<maxGroups) {
                batch.p[batch.n++]=detachEmpty();
                --budget;
                ++retired;
            }
            if (!batch.n) break;
            stats.poolBytes=groups*group;
            recycled.pendingBytes+=retired*group;
            lock.unlock();
            while (batch.n) {
                auto *p=batch.p[--batch.n];
                memset(p,0,group);
                Alloc::drop(p);
            }
            lock.lock();
            recycled.pendingBytes-=retired*group;
            recycled.returnedBytes+=retired*group;
        } while (budget);
        lock.unlock();
    }
    // A partial zero overwrite releases its mapping only if neither side
    // contains live bytes. This check is non-mutating for atomic preflight.
    static bool restZero(const uint8_t *p,size_t skip,size_t chunk) {
        static constexpr uint8_t zeros[page]={};
        const size_t end=skip+chunk;
        return (!skip || !memcmp(p,zeros,skip)) &&
               (end==page || !memcmp(p+end,zeros,page-end));
    }
    Status commit(size_t at,size_t n,Batch &batch) {
        static constexpr uint8_t zeros[page]={};
        constexpr size_t slots=maxWrite/page+1;
        enum Action : uint8_t { Copy, Hole, Release };
        Action plan[slots];
        size_t missing=0, returned=0;
        for (size_t pos=0,k=0;pos<n;++k) {
            const size_t i=(at+pos)/page, skip=(at+pos)%page;
            const size_t chunk=n-pos<page-skip ? n-pos : page-skip;
            const auto *p=disk.pages[i];
            plan[k]=Copy;
            if (!memcmp(stage+pos,zeros,chunk)) {
                if (!p) plan[k]=Hole;
                else if (restZero(p,skip,chunk)) { plan[k]=Release; ++returned; }
            } else if (!p) ++missing;
            pos+=chunk;
        }
        // Include every partial release in the same atomic net-change test.
        const size_t target=disk.resident-returned*page+missing*page;
        if (target>stats.cap) return Status::NoSpace;
        if (target>stats.poolBytes+batch.n*group) return Status::NoMemory;
        while (target>stats.poolBytes) {
            uint32_t g=heads[Vacant];
            unlinkGroup(g);
            slabs[g]=batch.p[--batch.n];
            ++groups;
            stats.poolBytes+=group;
            link(g);
        }
        for (size_t pos=0,k=0;pos<n;++k) {
            const size_t i=(at+pos)/page, skip=(at+pos)%page;
            const size_t chunk=n-pos<page-skip ? n-pos : page-skip;
            if (plan[k]==Release) {
                releasePage(i);
                ++recycled.zeroPages;
                if (chunk!=page) ++recycled.splitZero;
            }
            pos+=chunk;
        }
        for (size_t pos=0,k=0;pos<n;++k) {
            const size_t i=(at+pos)/page, skip=(at+pos)%page;
            const size_t chunk=n-pos<page-skip ? n-pos : page-skip;
            if (plan[k]==Copy) {
                if (!disk.pages[i]) mapPage(i);
                memcpy(disk.pages[i]+skip,stage+pos,chunk);
            }
            pos+=chunk;
        }
        stats.usedBytes=disk.resident;
        return Status::Ok;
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
    Status open(const plr_volatile_input &in,const vr_crypto &crypto,size_t growTo=0,
                bool reclaim=false) {
        if (disk.pages || !valid(in) || overlap(this,sizeof(*this),in.table.p,in.table.n))
            return Status::BadArgument;
        if (reclaim && !growTo) return Status::BadArgument;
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
            prefixBytes=indexBytes;
            if (reclaim) {
                static_assert((logical/page*sizeof(uint16_t))%group==0 &&
                              (512*MiB/group*sizeof(State))%group==0 &&
                              (512*MiB/group*sizeof(uint8_t*))%group==0 &&
                              maxWrite%group==0);
                owner=reinterpret_cast<uint16_t *>(base+prefixBytes);
                prefixBytes+=logical/page*sizeof(uint16_t);
                state=reinterpret_cast<State *>(base+prefixBytes);
                prefixBytes+=growTo/group*sizeof(State);
                stage=base+prefixBytes;
                prefixBytes+=maxWrite;
            }
            memset(base,0,prefixBytes);
            stats.tableBytes+=prefixBytes;
            for (size_t at=prefixBytes;at<spec.pieces[0].n;at+=group)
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
        if (state) initializePool();
        ready=true;
        return Status::Ok;
    }
    void close() {
        // The publisher quiesces requests before dropping its last reference.
        // A recycled pool may have holes anywhere, including at its head.
        if (state) {
            for (size_t i=0;i<stats.cap/group;++i) {
                if (!slabs[i]) continue;
                memset(slabs[i],0,group);
                if (i>=pinnedGroups) Alloc::drop(slabs[i]);
                slabs[i]=nullptr;
            }
        } else if (slabs) shrink(0);
        else if (disk.pages) {
            size_t left=used;
            for (unsigned i=0; left && i<spec.count; ++i) {
                size_t n=spec.pieces[i].n;
                if (n>left) n=left;
                memset(spec.pieces[i].p,0,n);
                left-=n;
            }
        }
        if (prefixBytes) memset(spec.pieces[0].p,0,prefixBytes);
        if (disk.pages) memset(spec.table.p,0,spec.table.n);
        ready=false;
        slabs=nullptr; owner=nullptr; state=nullptr; idle=0;
        stage=nullptr; recycled={}; prefixBytes=0;
        scanAt=0; packIssued=0; packDone=0;
        opSerial=0;
        for (auto &failure:first) failure={};
        used=groups=pinnedGroups=pieceOffset=piece=0;
        disk={}; spec={}; stats={};
    }
    bool matches(const uint8_t uuid[16]) const {
        return ready && uuid && same(uuid,expectedUUID,16);
    }
    plr_volatile_stats snapshot() const { return stats; }
    ReclaimStats recycling() const {
        auto value=recycled;
        value.idleBytes=idle*group;
        uint64_t done=__atomic_load_n(&packDone,__ATOMIC_RELAXED);
        value.pendingBytes+=packIssued-done;
        value.returnedBytes+=done;
        return value;
    }
    // Only the retained Data timer calls this. Never wait behind a request,
    // allocate memory, or run the allocator while holding the I/O gate.
    // Each successful slice visits <=1024 entries and copies <=16 KiB.
    template<class Lock>
    bool packStep(Lock &lock,const bool &online,PackStats &report) {
        if (!lock.try_lock()) { ++report.busy; return false; }
        const size_t floor=disk.resident>recycled.pinnedBytes ? disk.resident : recycled.pinnedBytes;
        if (!online || !ready || !state || stats.poolBytes<=floor ||
            (stats.poolBytes-floor<4*MiB && disk.resident+4*MiB>recycled.pinnedBytes)) {
            lock.unlock();
            return false;
        }
        unsigned moved=0, n=0;
        uint8_t *retired[4];
        while (idle<4 && n<1024 && moved<4 && report.scanned<logical/page) {
            if (packPage(scanAt)) ++moved;
            scanAt=(scanAt+1)%(logical/page);
            ++n;
            ++report.scanned;
        }
        report.moved+=moved;
        unsigned count=0;
        while (idle && count<4) retired[count++]=detachEmpty();
        stats.poolBytes=groups*group;
        packIssued+=count*group;
        lock.unlock();
        for (unsigned k=0;k<count;++k) {
            // Freeing an empty group cannot touch a live descriptor.
            memset(retired[k],0,group);
            Alloc::drop(retired[k]);
        }
        if (count) __atomic_add_fetch(&packDone,count*group,__ATOMIC_RELAXED);
        report.dropped+=count;
        return report.scanned<logical/page;
    }
    Refusal refusal(unsigned slot) const { return slot<3?first[slot]:Refusal{}; }
    template<class Lock,class Extent>
    Status discard(Lock &lock,const bool &online,const Extent *list,uint32_t count) {
        constexpr uint64_t blocks=logical/sector;
        if (!list || !count) return Status::BadArgument;
        // Validate every extent before modifying any of them. The block
        // storage driver owns the array throughout this synchronous call.
        for (uint32_t i=0;i<count;++i) {
            if (!list[i].blockCount || list[i].blockStart>=blocks ||
                list[i].blockCount>blocks-list[i].blockStart) return Status::BadArgument;
        }
        lock.lock();
        if (!ready || !online || !state) { lock.unlock(); return Status::Offline; }
        for (uint32_t j=0;j<count;++j) {
            const size_t end=(list[j].blockStart+list[j].blockCount)*sector;
            for (size_t at=list[j].blockStart*sector;at<end;) {
                const size_t i=at/page, skip=at%page;
                const size_t chunk=end-at<page-skip ? end-at : page-skip;
                if (disk.pages[i]) {
                    if (restZero(disk.pages[i],skip,chunk)) {
                        releasePage(i);
                        ++recycled.pagesTrimmed;
                        if (chunk!=page) ++recycled.splitTrim;
                    } else memset(disk.pages[i]+skip,0,chunk);
                }
                at+=chunk;
            }
        }
        ++recycled.unmaps;
        stats.usedBytes=disk.resident;
        Batch batch;
        finish(lock,batch);
        return Status::Ok;
    }
    template<class Lock,class Buffer,class Complete>
    Status submit(Lock &lock,const bool &online,Buffer &buf,bool input,bool output,
                  uint64_t block,uint64_t count,uint64_t capacityBytes,Complete complete,uint64_t startUs=0) {
        constexpr uint64_t blocks=logical/sector;
        if (input==output || !count || block>=blocks || count>blocks-block ||
            capacityBytes<count*sector) return Status::BadArgument;
        lock.lock();
        if (!ready || !online) { lock.unlock(); return Status::Offline; }
        const uint64_t at=block*sector, n=count*sector;
        if (output && stage) {
            if (n>maxWrite) { lock.unlock(); return Status::BadArgument; }
            Batch batch;
            provision(lock,online,at,n,batch);
            if (!ready || !online) { finish(lock,batch); return Status::Offline; }
            ++opSerial;
            if (buf.readBytes(0,stage,n)!=n) {
                memset(stage,0,n);
                ++stats.shortCopies;
                ++stats.writeOps;
                remember(Status::ShortCopy,true,block,count,startUs);
                finish(lock,batch);
                complete(Status::ShortCopy,0);
                return Status::Ok;
            }
            Status status=commit(at,n,batch);
            memset(stage,0,n);
            if (status==Status::NoSpace) ++stats.spaceRefusals;
            else if (status==Status::NoMemory) ++stats.allocRefusals;
            else ++stats.writeOps;
            if (status!=Status::Ok) remember(status,true,block,count,startUs);
            finish(lock,batch);
            if (status==Status::Ok) complete(Status::Ok,n);
            return status;
        }
        ++opSerial;
        if (output) {
            size_t need=0;
            for (uint64_t i=at/page; i<=(at+n-1)/page; ++i) {
                if (!disk.pages[i]) need+=page;
            }
            Status status=reserve(need);
            if (status!=Status::Ok) {
                if (status==Status::NoSpace) ++stats.spaceRefusals;
                else ++stats.allocRefusals;
                remember(status,true,block,count,startUs);
                lock.unlock();
                return status;
            }
        }
        IO<Buffer> op{*this,buf};
        bool oom=false;
        uint64_t done=ramSparseIO(disk,output,at,n,op,oom);
        stats.usedBytes=disk.resident;
        if (output) ++stats.writeOps;
        else ++stats.readOps;
        if (done!=n) {
            ++stats.shortCopies;
            remember(Status::ShortCopy,output,block,count,startUs);
        }
        lock.unlock();
        complete(done==n ? Status::Ok : Status::ShortCopy,done);
        return Status::Ok;
    }
};
}
