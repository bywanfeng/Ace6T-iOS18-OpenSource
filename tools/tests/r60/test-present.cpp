// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "PlrPresent.hpp"
#include "PlrSwipe.hpp"
#include "PlrA829.hpp"
#include <cassert>
#include <cstdio>
#include <initializer_list>
#include <thread>
#ifdef PLR_TEST_PANEL
#include "PlrDisplay.hpp"
#include <vector>
#endif

using namespace plrdisplay;
using P = PresentPath;
using I = plr2d::Input;

static void counters() {
    static_assert(presentUs(999) == 0 && presentUs(1000) == 1);
    static_assert(presentUs(uint64_t(UINT32_MAX) * 1000 - 1) == UINT32_MAX - 1);
    static_assert(presentUs(uint64_t(UINT32_MAX) * 1000 + 1000) == UINT32_MAX);
    static_assert(presentUs(UINT64_MAX) == UINT32_MAX);
    static_assert(presentStageUs(99999998u) == 99999998u);
    static_assert(presentStageUs(UINT32_MAX) == 99999999u);
    static_assert(unsigned(P::Rejected) == 0 && unsigned(P::Mismatch) == 9);
    PresentTiming sample{};
    assert(!sample.checked && !sample.storeEnd && !sample.check && sample.path == P::Rejected);
    PresentSampler policy{};
    assert(!presentPeriodic(0) && !presentRare(0));
    unsigned nominal = 0, fallback = 0, late = 0, slow = 0, failures = 0;
    for (unsigned i = 1; i <= 1048576; ++i) {
        assert(presentPeriodic(i) == (i == 1 || i == 16 || i == 64 || i == 128 || i == 512 || !(i % 2048)));
        assert(!policy.extra(P::Texture, 0, 16666, 49999));
        assert(!policy.extra(P::Image, 0, 4921, 21000));
        nominal += presentPeriodic(i);
        fallback += policy.extra(P::NotReady, 0, 7000, 18000);
        late += policy.extra(P::Texture, 0, 5200, 50000);
        slow += policy.extra(P::Image, 0, 16667, 18000);
        failures += policy.extra(P::Rejected, UINT32_MAX, UINT32_MAX, 0);
    }
    assert(nominal == 517 && fallback == 21 && late == 21 && slow == 21 && failures == 21);
    for (auto cause : {P::Staged, P::BadSurface, P::Import, P::Packet, P::Submit, P::Mismatch}) {
        assert(policy.extra(cause, 0, 9000, 10000));
        assert(policy.extra(cause, 0, 9000, 10000));
        assert(!policy.extra(cause, 0, 9000, 10000));
    }
}

static void packets() {
    plr2d::Packet p{};
    const size_t bytes = plr2d::page(size_t(5376) * plr2d::srcH);
    assert(plr2d::selectInput(5376, bytes, true) == I::Texture);
    assert(plr2d::selectInput(5376, bytes - 1, true) == I::Staged);
    assert(plr2d::selectInput(plr2d::compactPitch, bytes, false) == I::Staged);
    assert(p.build(1272, 2800, 5376, I::Texture));
    assert(p.build(1272, 2800, plr2d::compactPitch, I::ImageBuffer));
    assert(p.build(1080, 2378, plr2d::srcPitch, I::Staged));
    assert(!p.build(1272, 2800, 1, I::Texture));
}

static void history() {
    HidHistory ring{};
    assert(!ring.before(UINT64_MAX).sequence);
    ring.push(10, 0);
    ring.push(10, 4);
    ring.push(0, 1);
    assert(!ring.before(UINT64_MAX).sequence);
    for (unsigned n=1;n<=200;++n) ring.push(100+n, 1+n%3);
    assert(!ring.before(172).sequence);
    assert(ring.before(173).sequence==73);
    assert(ring.before(299).sequence==199);
    assert(ring.before(UINT64_MAX).sequence==200);
    ring.published=UINT32_MAX;
    ring.push(400, 1);
    assert(ring.before(UINT64_MAX).sequence==1 && !ring.before(300).sequence);
    HidHistory race{};
    std::thread writer([&] {
        for (unsigned n=1;n<=200000;++n) race.push(8ull*n,1+n%3);
    });
    for (unsigned n=1;n<=200000;++n) {
        const auto cutoff=8ull*n;
        const auto hit=race.before(cutoff);
        assert(!hit.sequence || (hit.ticks<=cutoff && hit.ticks==8ull*hit.sequence &&
                                 hit.phase==1+hit.sequence%3));
    }
    writer.join();
    assert(race.before(UINT64_MAX).sequence==200000);
}

static SwipeFrame timed(unsigned frame, uint64_t base, unsigned cost=10000) {
    return {base-10,base,base+10,base+10+cost,base+20+cost,frame+1,frame,frame,2};
}

static void windows() {
    PostedFrame posted{};
    SwipeFrame row{};
    assert(!posted.match(0,1,2,3,row));
    posted.save(21,10,110,140);
    assert(posted.match(9,100,145,150,row));
    assert(row.attempt==21 && row.frame==10 && row.post==140 && row.retire==150);
    assert(!posted.match(8,100,145,150,row));  // another writer or missing frame
    assert(!posted.match(10,100,145,150,row));
    assert(!posted.match(9,0,145,150,row));    // blank or unvalidated
    assert(!posted.match(9,111,145,150,row));
    assert(!posted.match(9,100,139,150,row));
    assert(!posted.match(9,100,145,144,row));
    SwipeWindow w{};
    SwipeSample out[3]{};
    auto stale=timed(1,1000000);
    stale.hid=stale.valid-500001;
    assert(!w.push(stale,out));
    auto future=timed(2,1020000);
    future.hid=future.valid+1;
    assert(!w.push(future,out));
    assert(w.push(timed(3,1040000,16667),out)==3);
    assert(out[0].mode==1 && out[1].mode==1 && out[2].mode==2);
    assert(!out[0].row.sequence && !out[1].row.sequence && !out[1].row.hid);
    for (unsigned i=0;i<3;++i) assert(out[i].row.frame==i+1);
    assert(w.push(timed(4,1060000),out)==1 && out[0].mode==3);
    assert(w.push(timed(5,1080000),out)==1 && out[0].mode==3);
    assert(!w.push(timed(6,1100000,25000),out)); // bounded slow bursts
    assert(w.push(timed(7,3120000),out)==3 && out[2].mode==2);
    assert(w.push(timed(8,13120000,33333),out)==3 && out[2].mode==2);
    assert(!w.push(timed(10,13160000),out)); // discontinuity cannot fill tail
    SwipeWindow gaps{};
    assert(gaps.push(timed(1,1000000),out)==1 && out[0].mode==0);
    assert(gaps.push(timed(2,1033334),out)==2 && out[1].mode==2);
    SwipeWindow sparse{};
    unsigned lines=0;
    for (unsigned i=1;i<=6000;++i) lines+=sparse.push(timed(i,20000ull*i,18000),out);
    assert(lines<120);
}

static void longGaps() {
    SwipeWindow w{};
    SwipeSample out[3]{};
    auto idle=timed(1,1000000);
    idle.sequence=idle.phase=idle.hid=0;
    assert(!w.push(idle,out));
    auto tap=timed(2,2200000);
    tap.hid=1050000;
    tap.phase=1;
    assert(w.push(tap,out)==2 && out[1].mode==2 && out[1].row.hid==1050000);
    auto moving=timed(3,6700000);
    moving.hid=2300000;
    assert(w.push(moving,out)==3 && out[2].mode==2 && out[2].row.hid==2300000);
    GapBins bins[3]{};
    GapTotals totals{};
    GapPoll poll{};
    HidHistory hid{};
    GapEvent e{};
    assert(!totals.record(1,1000000,1000000,0,{},0,e));
    hid.push(1050000,1,totals.latest());
    hid.push(1100000,3,totals.latest());
    auto first=hid.before(2200000).earliestAfter(totals.latest());
    assert(first.ticks==1050000 && first.sequence==1 && !first.moveTicks);
    assert(!poll.pending(1,1000000,first,1050000,1149999,e));
    assert(poll.pending(1,1000000,first,1050000,1150000,e) && e.kind==3 && e.age==100000);
    assert(!poll.pending(1,1000000,first,1050000,1180000,e));
    assert(totals.record(2,2200000,2200000,1000000,first,first.ticks,e));
    assert(e.kind==1 && e.phase==1 && e.age==1150000 && e.gap==1200000);
    hid.push(2300000,1,totals.latest());
    for(unsigned i=0;i<500;++i)hid.push(2305000+i*8000,2,totals.latest());
    first=hid.before(6700000).earliestAfter(totals.latest());
    assert(first.ticks==2300000 && first.sequence==3 && first.moveTicks>2200000);
    assert(poll.pending(2,2200000,first,2300000,6500000,e) && e.age==4200000);
    assert(totals.record(3,6700000,6700000,2200000,first,first.ticks,e));
    assert(e.kind==2 && e.age==4400000 && e.gap==4500000);
    assert(totals.record(4,12700000,12700000,6700000,{},0,e));
    assert(e.kind==0 && !e.input && e.gap==6000000 && !e.age);
    assert(!totals.record(6,12800000,12800000,12700000,{},0,e));
    unsigned f;
    uint64_t tick;
    assert(totals.snapshot(f,tick,bins) && f==6 && tick==12800000);
    assert(bins[0].total()==1 && bins[0].bins[7]==1 && bins[0].peak==6000000);
    assert(bins[1].total()==1 && bins[1].bins[6]==1 && bins[1].peak==1200000);
    assert(bins[2].total()==1 && bins[2].bins[6]==1 && bins[2].peak==4500000);
    assert(poll.publish(f,tick) && !poll.publish(f,tick+15000000));
    assert(poll.publish(f+1,tick+15000000));
    constexpr unsigned bounds[]={16667,33334,50000,100000,500000,1000000,5000000};
    for(unsigned i=0;i<7;++i)
        assert(GapTotals::bin(bounds[i]-1)==i && GapTotals::bin(bounds[i])==i+1);
    GapTotals concurrent{};
    std::thread writer([&] {
        for (unsigned i=1;i<=100000;++i)
            concurrent.record(i,i,i,i-1,{},0,e);
    });
    for(unsigned i=0;i<100000;++i) {
        if(concurrent.snapshot(f,tick,bins) && f) assert(tick==f && bins[0].total()==f-1);
    }
    writer.join();
    assert(concurrent.snapshot(f,tick,bins) && f==100000 && bins[0].total()==99999);
    puts("PASS 1.2s tap, 4.5s rolling HID, 6s idle, no-retire poll, 99999 histogram intervals");
}

#ifdef PLR_TEST_PANEL
static void route() {
    plrtouch::Route r;
    int rc=0;
    assert(r.open(geometry,{&rc,[](void *context, const uint8_t *, size_t) {
        return *static_cast<int *>(context);
    }}));
    uint16_t x=100,y=100;
    uint8_t id=3;
    auto phase=[&](unsigned count){
        const bool held=r.held()!=0;
        auto result=r.publish(count,&x,&y,&id);
        if(!result.sent || !result.accepted())return 0;
        return count?(held?2:1):3;
    };
    assert(!phase(0));
    rc=5;assert(!phase(1));
    rc=0;assert(phase(1)==1 && !phase(1));
    ++x;assert(phase(1)==2 && phase(0)==3 && !phase(0));
    assert(phase(1)==1);
    id=255;assert(!phase(1));
}

static void panel(plrtouch::Layout l) {
    constexpr uint32_t pixel = 0x112233, guard = 0x68887766;
    const unsigned gpuRow = plr2d::pitch(l.panelW) / 4, panelRow = l.panelW + 4u;
    std::vector<uint32_t> source(1344u * l.viewH, pixel);
    std::vector<uint32_t> scaled(gpuRow * l.panelH, pixel);
    std::vector<uint32_t> output(panelRow * l.panelH, guard);
    Surface src{uintptr_t(source.data()), source.size()*4, 5376, l.viewW, l.viewH};
    Surface gpu{uintptr_t(scaled.data()), scaled.size()*4, gpuRow*4, l.panelW, l.panelH};
    Surface dst{uintptr_t(output.data()), output.size()*4, panelRow*4, l.panelW, l.panelH};
    assert(checkScaled(gpu, src));
    scaled[0] ^= 1;
    assert(!checkScaled(gpu, src));
    scaled[0] = pixel;
    copyScaled(dst, gpu);
    for (unsigned i = 0; i < output.size(); ++i)
        assert(output[i] == (i % panelRow < l.panelW ? (pixel | 0xff000000u) : guard));
    assert(render(dst, src));
    assert(!render(dst, dst));
}
#endif

int main() {
    counters();
    packets();
    history();
    windows();
    longGaps();
    puts("PASS HID cutoff, overwrite and concurrency, retirement matching, pre/post window and throttling");
#ifdef PLR_TEST_PANEL
    route();
    panel(geometry);
    panel(reduced);
    puts("PASS both display geometries, sampled pixel mismatch and row guards");
#endif
    puts("PASS saturated timings, sparse reports, independent failure and delay buckets, A829 packets");
}
