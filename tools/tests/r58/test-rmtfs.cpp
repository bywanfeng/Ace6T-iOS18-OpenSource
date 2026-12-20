// SPDX-License-Identifier: BSD-2-Clause-Patent
// Synthetic fixtures only. No device, firmware, partition or filesystem inputs.
#include "PlrRmtfsRam.hpp"
#include <cstdio>
#include <cstdlib>
#include <cstring>

using namespace plrrmtfs;
using S = Status;
static unsigned checks;
#define CHECK(cond) do { ++checks; if (!(cond)) { std::fprintf(stderr, "RMTFS model line %d\n", __LINE__); std::abort(); } } while (0)

static constexpr uint32_t node = 37;
static constexpr size_t kBytes = 8*kSector;
static uint8_t bases[kVolumes][kBytes], pool[kDirty*kSector], scratch[2*kBytes];
static Store state{};
static const Text labels[] = {text("modemst1"), text("modemst2"), text("fsc"), text("fsg"),
                              text("oem_stanvbk"), text("oem_dycnvbk")};
static const Text paths[] = {text("/boot/modem_fs1"), text("/boot/modem_fs2"), text("/boot/modem_fsc"),
                             text("/boot/modem_fsg"), text("/oem/nvbk/static"), text("/oem/nvbk/dynamic")};
static uint8_t pattern(size_t i, size_t j) { return uint8_t(i*41 + (j/kSector)*7 + j); }
static void verifyOriginals() {
    for (unsigned i = 0; i < kVolumes; ++i)
        for (size_t j = 0; j < kBytes; ++j)
            CHECK(bases[i][j] == pattern(i,j));
}

static void namesAndSlots() {
    auto &s = state;
    Handle h{};
    CHECK(open(s,node,paths[0],h) == S::NotReady);
    CHECK(start(s,node,Slot::A,nullptr,kSector,2) == S::BadArgument);
    CHECK(start(s,node,Slot::A,pool,kSector-1,2) == S::BadArgument);
    CHECK(start(s,node,Slot::A,pool,sizeof pool + kSector,2) == S::BadArgument);
    CHECK(start(s,node,Slot::A,pool,kSector,0) == S::BadArgument);
    CHECK(start(s,node,Slot::A,pool,kSector,2) == S::Ok);
    CHECK(start(s,node,Slot::A,pool,kSector,2) == S::Duplicate);
    CHECK(open(s,node,paths[0],h) == S::NotReady);
    const Text bad[] = {text("modemst1"), text("/boot/../modem_fs1"), text("/boot/modem_fs1/"),
        text("/boot/modem_fs1\0"), text("/boot/modem_fs1\0extra"), text("/boot/modem_fs1_a"),
        text("/boot/modem_fsg_b"), text("/boot/fsc"), text("/boot/modem_study"), text("/boot/modem_tng"),
        text("/boot/modem_tunning"), text("/oppo/oem_partition"), text("/oem/nvbk/Static"),
        text("/oppo/oem_partion "), {nullptr, 12}, {"/boot/modem_fs1", SIZE_MAX}};
    for (auto path : bad) CHECK(open(s,node,path,h) == S::Unknown);
    CHECK(provide(s,Slot::A,labels[0],bases[0],kBytes,kBytes) == S::Unknown);
    CHECK(provide(s,Slot::A,text("modemst1_b"),bases[0],kBytes,kBytes) == S::Unknown);
    CHECK(provide(s,Slot::B,text("modemst1_b"),bases[0],kBytes,kBytes) == S::WrongSlot);
    CHECK(provide(s,Slot::Shared,text("modemst1_a"),bases[0],kBytes,kBytes) == S::Unknown);
    CHECK(provide(s,Slot::Shared,text("modem_fs1"),bases[0],kBytes,kBytes) == S::Unknown);
    CHECK(provide(s,Slot::Shared,labels[1],bases[1],kBytes,kBytes-1) == S::Bounds);
    CHECK(provide(s,Slot::Shared,labels[1],nullptr,kBytes,kBytes) == S::Bounds);
    CHECK(provide(s,Slot::Shared,labels[1],bases[1],0,0) == S::Bounds);
    CHECK(provide(s,Slot::Shared,labels[1],bases[1],kBytes-1,kBytes-1) == S::Bounds);
    CHECK(provide(s,Slot::Shared,labels[1],pool,kSector,kSector) == S::Overlap);
    CHECK(provide(s,Slot::A,text("modemst1_a"),bases[0],kBytes,kBytes) == S::Ok);
    CHECK(provide(s,Slot::Shared,labels[0],bases[0],kBytes,kBytes) == S::Duplicate);
    CHECK(provide(s,Slot::Shared,labels[1],bases[0],kBytes,kBytes) == S::Overlap);
    CHECK(provide(s,Slot::Shared,labels[1],bases[1],kBytes,kBytes) == S::Ok);
    CHECK(provide(s,Slot::Shared,labels[2],bases[2],kBytes,kBytes) == S::Ok);
    CHECK(open(s,node+1,paths[0],h) == S::WrongNode);
    CHECK(open(s,node,paths[0],h) == S::Ok);
    Handle other{}, again{};
    CHECK(open(s,node,paths[1],other) == S::Ok && other.caller != h.caller);
    CHECK(open(s,node,paths[2],again) == S::Capacity);
    CHECK(open(s,node,paths[0],again) == S::Ok && again.caller == h.caller && s.openCount == 2);
    CHECK(close(s,node+1,h) == S::WrongNode);
    CHECK(close(s,node,again) == S::Ok && close(s,node,h) == S::Stale);
    CHECK(open(s,node,paths[2],again) == S::Ok && again.caller != h.caller);
    shutdown(s);
}

static void transfers() {
    Store &s = state;
    CHECK(start(s,node,Slot::Shared,pool,3*kSector,kVolumes) == S::Ok);
    Handle hs[kVolumes]{};
    const Vector first{0,1,0};
    for (unsigned i = 0; i < kVolumes; ++i) {
        CHECK(provide(s,Slot::Shared,labels[i],bases[i],kBytes,kBytes) == S::Ok);
        CHECK(open(s,node,paths[i],hs[i]) == S::Ok);
        CHECK(read(s,node,hs[i],&first,1,scratch,kSector) == S::Ok && !std::memcmp(scratch,bases[i],kSector));
    }
    Handle alias{};
    CHECK(open(s,node,text("/oppo/oem_partion"),alias) == S::Ok && alias.caller == hs[4].caller);
    CHECK(sync(s,node,alias) == S::VolatileOnly);
    CHECK(sync(s,node+1,alias) == S::WrongNode);
    std::memset(scratch,0xe7,sizeof scratch);
    CHECK(write(s,node,alias,&first,1,scratch,kSector) == S::Ok && s.used == 1);
    CHECK(read(s,node,hs[5],&first,1,scratch,kSector) == S::Ok && !std::memcmp(scratch,bases[5],kSector));
    CHECK(read(s,node,hs[4],&first,1,scratch,kSector) == S::Ok && scratch[0] == 0xe7);
    CHECK(close(s,node,alias) == S::Ok);
    CHECK(read(s,node,hs[4],&first,1,scratch,kSector) == S::Stale);
    Handle reopened{};
    CHECK(open(s,node,paths[4],reopened) == S::Ok && reopened.caller != alias.caller);
    CHECK(read(s,node,reopened,&first,1,scratch,kSector) == S::Ok && scratch[kSector-1] == 0xe7);
    const auto h = hs[0];
    const Vector ops[] = {{7,1,0},{1,1,kSector}};
    std::memset(scratch,0x55,kSector);
    std::memset(scratch+kSector,0xaa,kSector);
    CHECK(write(s,node,h,ops,2,scratch,sizeof scratch) == S::Ok && s.used == 3);
    std::memset(scratch,0x23,sizeof scratch);
    const Vector all{0,8,0};
    CHECK(read(s,node,h,&all,1,scratch,sizeof scratch) == S::Ok);
    for (size_t i = 0; i < kBytes; ++i)
        CHECK(scratch[i] == (i/kSector == 7 ? 0x55 : i/kSector == 1 ? 0xaa : bases[0][i]));
    const Vector overBudget[] = {{1,1,0},{2,1,kSector}};
    std::memset(scratch,0x77,sizeof scratch);
    CHECK(write(s,node,h,overBudget,2,scratch,sizeof scratch) == S::Capacity && s.used == 3);
    CHECK(read(s,node,h,overBudget,2,scratch,sizeof scratch) == S::Ok);
    CHECK(scratch[0] == 0xaa && scratch[kSector] == bases[0][2*kSector]);
    std::memset(scratch,0x99,sizeof scratch);
    CHECK(write(s,node,h,ops,2,scratch,sizeof scratch) == S::Ok && s.used == 3);
    CHECK(read(s,node,hs[1],ops,2,scratch,sizeof scratch) == S::Ok && scratch[0] == bases[1][7*kSector]);
    const Vector bad[] = {{8,1,0},{7,2,0},{1,0,0},{UINT32_MAX,1,0},{1,UINT32_MAX,0},
                          {2,1,SIZE_MAX},{2,1,SIZE_MAX-3},{0,1,sizeof scratch-1}};
    for (const auto &op : bad) {
        const Vector pair[] = {{1,1,0},op};
        std::memset(scratch,0x88,sizeof scratch);
        CHECK(write(s,node,h,pair,2,scratch,sizeof scratch) == S::Bounds);
        CHECK(read(s,node,h,pair,2,scratch,sizeof scratch) == S::Bounds && scratch[0] == 0x88);
        CHECK(read(s,node,h,pair,1,scratch,kSector) == S::Ok && scratch[0] == 0x99);
    }
    CHECK(read(s,node,h,ops,0,scratch,sizeof scratch) == S::BadArgument);
    CHECK(read(s,node,h,nullptr,1,scratch,kSector) == S::BadArgument);
    CHECK(write(s,node,h,ops,SIZE_MAX,scratch,sizeof scratch) == S::BadArgument);
    CHECK(write(s,node,h,ops,1,nullptr,sizeof scratch) == S::BadArgument);
    CHECK(read(s,node,h,ops,1,bases[1],kBytes) == S::Overlap);
    CHECK(read(s,node,h,ops,1,pool,kSector) == S::Overlap);
    CHECK(write(s,node,h,ops,1,pool,kSector) == S::Overlap);
    CHECK(write(s,node+1,h,ops,1,scratch,sizeof scratch) == S::WrongNode);
    const Vector overlap[] = {{1,2,0},{2,2,kSector}};
    CHECK(read(s,node,h,overlap,2,scratch,sizeof scratch) == S::Overlap);
    CHECK(write(s,node,h,overlap,2,scratch,sizeof scratch) == S::Overlap);
    verifyOriginals();
    shutdown(s);
    CHECK(!s.used && !s.openCount && !s.pool && !s.source[0].bytes);
    for (unsigned i = 0; i < 3*kSector; ++i) CHECK(!pool[i]);
    CHECK(read(s,node,h,ops,1,scratch,sizeof scratch) == S::NotReady);
    CHECK(start(s,node,Slot::B,pool,kSector,1) == S::Ok && s.generation != h.generation);
    CHECK(open(s,node,paths[0],hs[0]) == S::NotReady);
    CHECK(provide(s,Slot::B,text("modemst1_b"),bases[0],kBytes,kBytes) == S::Ok);
    CHECK(open(s,node,paths[0],hs[0]) == S::Ok && hs[0].caller != h.caller);
    CHECK(read(s,node,h,ops,1,scratch,sizeof scratch) == S::Stale);
    const Handle mixed{h.generation,hs[0].caller};
    CHECK(write(s,node,mixed,ops,1,scratch,sizeof scratch) == S::Stale);
    CHECK(read(s,node,hs[0],ops,1,scratch,sizeof scratch) == S::Ok && scratch[0] == bases[0][7*kSector]);
    shutdown(s);
    shutdown(s);
    verifyOriginals();
}

static void limitsAndOracle() {
    Store &s = state;
    static uint8_t image[(kDirty + 1)*kSector], oracle[sizeof image], tx[sizeof image], rx[sizeof image];
    for (size_t i = 0; i < sizeof image; ++i) image[i] = oracle[i] = pattern(3,i);
    CHECK(start(s,node,Slot::Shared,pool,sizeof pool,kVolumes) == S::Ok);
    CHECK(provide(s,Slot::Shared,labels[3],image,sizeof image,sizeof image) == S::Ok);
    Handle h{};
    CHECK(open(s,node,paths[3],h) == S::Ok);
    Vector v{0,uint32_t(kMaxTransfer+1),0};
    CHECK(write(s,node,h,&v,1,tx,sizeof tx) == S::Capacity && !s.used);
    CHECK(read(s,node,h,&v,1,rx,sizeof rx) == S::Capacity);
    Vector list[kMaxVectors]{};
    for (unsigned i = 0; i < kMaxVectors; ++i) list[i] = {i,1,i*kSector};
    CHECK(write(s,node,h,list,kMaxVectors,tx,sizeof tx) == S::Ok && s.used == kMaxVectors);
    std::memset(oracle,0,kMaxVectors*kSector);
    uint32_t seed = 58;
    auto random32 = [&]() { seed = seed*1664525u + 1013904223u; return seed; };
    for (unsigned i = 0; i < 1024; ++i) {
        v.count = 1 + random32()%9;
        v.sector = random32() % (kDirty + 1 - v.count);
        v.bufferOffset = random32()%513;
        const auto bytes = v.count*kSector;
        const auto off = v.sector*kSector;
        std::memset(tx+v.bufferOffset,int(random32() & 255),bytes);
        CHECK(write(s,node,h,&v,1,tx,sizeof tx) == S::Ok);
        std::memcpy(oracle+off,tx+v.bufferOffset,bytes);
        CHECK(read(s,node,h,&v,1,rx,sizeof rx) == S::Ok);
        CHECK(!std::memcmp(rx+v.bufferOffset,oracle+off,bytes));
    }
    for (unsigned i = 0; i < 2; ++i) {
        v = {i*128,128,0};
        CHECK(read(s,node,h,&v,1,rx,sizeof rx) == S::Ok);
        CHECK(!std::memcmp(rx,oracle+v.sector*kSector,128*kSector));
        CHECK(write(s,node,h,&v,1,rx,sizeof rx) == S::Ok);
    }
    CHECK(s.used == kDirty);
    v = {uint32_t(kDirty),1,0};
    CHECK(write(s,node,h,&v,1,tx,sizeof tx) == S::Capacity);
    CHECK(read(s,node,h,&v,1,rx,sizeof rx) == S::Ok);
    CHECK(!std::memcmp(rx,image+kDirty*kSector,kSector));
    CHECK(close(s,node,h) == S::Ok);
    s.lastCaller = UINT32_MAX;
    CHECK(open(s,node,paths[3],h) == S::Capacity && !s.openCount);
    shutdown(s);
    for (auto x : pool) CHECK(!x);
    for (size_t i = 0; i < sizeof image; ++i) CHECK(image[i] == pattern(3,i));
    s.generation = UINT32_MAX;
    CHECK(start(s,node,Slot::Shared,pool,sizeof pool,kVolumes) == S::Capacity);
}

int main() {
    for (unsigned i = 0; i < kVolumes; ++i)
        for (size_t j = 0; j < kBytes; ++j) bases[i][j] = pattern(i,j);
    namesAndSlots();
    transfers();
    limitsAndOracle();
    std::printf("PASS RMTFS RAM model, %u checks, %zu metadata bytes, %zu pool ceiling\n",
                checks,sizeof(Store),sizeof pool);
}
