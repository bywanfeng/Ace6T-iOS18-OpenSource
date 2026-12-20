// SPDX-License-Identifier: BSD-2-Clause-Patent
// Synthetic memory only. No real SMEM, PAS, GLINK or device access.
#include "PlrModemRuntime.hpp"
#include <cassert>
#include <cstdio>
#include <cstring>
#ifdef PLR_TEST_PINNED
#include "PlrMpssOwner.hpp"
#else
// Source-only CI: compile just the actual guard against the fields it reads.
// --local also runs it with the complete pinned transport, owner and QRTR.
struct PlrMpssGlinkFifo {
    volatile uint32_t *head, *tail;
    volatile uint8_t *data;
    uint32_t length;
};
struct PlrMpssGlink {
    PlrMpssGlinkFifo tx, rx;
    unsigned next_lcid, dropped, broken;
};
namespace plrmpss {
struct PongTransport {
#include "valid-wire.inc"
};
}
#endif
using namespace plrmpss;
static uint32_t desc[8];
alignas(8) static uint8_t fifo[0x8000];

static PlrMpssGlink wire() {
    // Stock C11 item 478, words 0..3 are TX tail/head, RX tail/head.
    PlrMpssGlink g{};
    g.next_lcid=1;
    g.tx={desc+1,desc,fifo,0x4000};
    g.rx={desc+3,desc+2,fifo+0x4000,0x4000};
    return g;
}
static void ranges() {
    auto g=wire();
    assert(PongTransport::validWire(g));
    unsigned count=0;
    auto reject=[&](const PlrMpssGlink &bad) {
        assert(!PongTransport::validWire(bad));
        ++count;
    };
    for (unsigned i=0;i<4;++i) {
        auto bad=g;
        const auto original=desc+(i^1);
        volatile uint32_t **slots[]={&bad.tx.head,&bad.tx.tail,&bad.rx.head,&bad.rx.tail};
        for (unsigned j=0;j<4;++j) if (desc+j!=original) {
            *slots[i]=desc+j;
            reject(bad);
        }
        for (unsigned j=0;j<2;++j) {
            *slots[i]=reinterpret_cast<volatile uint32_t *>(fifo+0x4000*j+128);
            reject(bad);
        }
        *slots[i]=nullptr; reject(bad);
        *slots[i]=reinterpret_cast<volatile uint32_t *>(fifo+1); reject(bad);
        *slots[i]=reinterpret_cast<volatile uint32_t *>(UINTPTR_MAX-3); reject(bad);
        desc[i]=3; reject(g);
        desc[i]=0x4000; reject(g);
        desc[i]=0;
    }
    auto bad=g; bad.rx.data=fifo+8; reject(bad);
    bad=g; bad.tx.data=fifo+0x3ff8; reject(bad);
    bad=g; bad.rx.data=reinterpret_cast<volatile uint8_t *>(UINTPTR_MAX-2); reject(bad);
    bad=g; bad.tx.data=nullptr; reject(bad);
    bad=g; bad.tx.length=0x4001; reject(bad);
    bad=g; bad.rx.length=128; reject(bad);
    bad=g; bad.rx.length=0x100008; reject(bad);
    bad=g; bad.next_lcid=0; reject(bad);
    bad=g; bad.broken=1; reject(bad);
    bad=g; bad.dropped=1; reject(bad);
    // The first invalid pointer is aligned but unreadable. A later overlap
    // must be detected before loading even the first descriptor word.
    bad=g; bad.tx.head=reinterpret_cast<volatile uint32_t *>(uintptr_t(4));
    bad.rx.data=fifo+128; reject(bad);
    assert(count==51);
    for (unsigned i=0;i<128;++i) {
        for (unsigned j=0;j<4;++j) desc[j]=((i*73+j*111)*8)&16383;
        assert(PongTransport::validWire(g));
    }
    std::memset(desc,0,sizeof desc);
    std::printf("PASS %u rejected layouts, 129 valid layouts\n",count);
}

struct TestReceipt {
    uint32_t fid=0x42000205, arginfo=1, calls=1, status=0;
    uint64_t args[4]={38}, x0=0, x1=0;
};
static void stages() {
    constexpr uint64_t t=0x100000013ULL;
    Runtime r{};
    TestReceipt receipt;
    r.observe({smem::NoInbound,12,0,0},t);
    assert(!r.ready(t) && !r.powered(t));
    const auto stale=r.generation();
    receipt.args[0]=4;
    assert(!r.auth(stale,receipt,t));
    receipt.args[0]=38;
    assert(!r.auth(stale,receipt,t));
    const auto epoch=r.generation();
    assert(r.auth(epoch,receipt,t) && !r.powered(t));
#ifdef PLR_TEST_PINNED
    const auto clock=[](const void *ctx) { return *static_cast<const uint64_t *>(ctx); };
    uint64_t now=t;
    static Owner o{};
    auto g=wire();
    assert(!o.attach(r,g,17,29,t,nullptr,true,clock,&now));
#endif
    receipt.args[0]=4;
    assert(r.auth(epoch,receipt,t) && r.powered(t) && !r.ready(t));
#ifdef PLR_TEST_PINNED
    assert(!o.attach(r,g,17,29,t,nullptr,false,clock,&now));  // no exclusive ownership
    auto bad=g; bad.rx.data=fifo+8;
    assert(!o.attach(r,bad,17,29,t,nullptr,true,clock,&now));
    assert(!o.attach(r,g,17,17,t,nullptr,true,clock,&now));
    assert(o.attach(r,g,17,29,t,nullptr,true,clock,&now));
    assert(!o.request(Query::Card,100)); // no real HELLO / service / ready sample
    ++now;
    desc[3]=7;
    assert(!o.poll(t+1));
    assert(!desc[0] && !desc[1] && !desc[2] && desc[3]==7);
    for (auto byte:fifo) assert(!byte);
    desc[3]=0;
    assert(!r.powered(t+1) && epoch!=r.generation());
    receipt.args[0]=38;
    assert(r.auth(r.generation(),receipt,t+1));
    receipt.args[0]=4;
    assert(r.auth(r.generation(),receipt,t+1));
#endif
    r.observe({smem::Valid,31,2,0},t+2);
    assert(r.ready(t+2) && r.status(t+2)==ENXIO);
    assert(!r.ready(t+12002) && !r.powered(t+12002));
    r.observe({smem::Valid,31,2,0},t+12003);
    assert(!r.ready(t+12003));
    std::puts("PASS generation, PAS order, ready and freshness gates");
}
int main() { ranges(); stages(); }
