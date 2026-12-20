// SPDX-License-Identifier: BSD-2-Clause-Patent
// Test the real pinned Pong receipt table by sending through RAM rings.
#include "pong-peer.hpp"

namespace {
unsigned count(const Rig &r) {
    unsigned n=0;
    for (const auto &v:r.owner.qrtr.qmi_receipts) if (v.used) ++n;
    return n;
}
unsigned debt(const Rig &r,uint32_t port=service) {
    for (const auto &v:r.owner.qrtr.tx_flow)
        if (v.used && v.node==peer && v.port==port) return v.pending;
    return 0;
}
void send(Rig &r,uint16_t tx,uint32_t port=service) {
    CHECK(!r.send(client,port,request(tx,kCardStatus)));
    r.step(); r.step();
}
Bytes answer(uint16_t tx) { return report(kCardStatus,cards({emptyCard}),tx); }
void capacity(Rig &r) {
    r.setup();
    // 25 full windows plus six requests, all expired in the application.
    // No mutation of the flow or receipt counters by the test.
    for (unsigned k=0;k<26;++k) r.inject(control(4,11,1+256*k,service+k));
    for (unsigned tx=1;tx<=256;++tx) {
        const auto port=service+(tx-1)/10;
        send(r,tx,port);
        r.owner.forget(client,port,tx);
        CHECK(!r.owner.slot(client,port,tx,false) && count(r)==tx);
    }
    auto &q=r.owner.qrtr;
    const auto before=q.tx;
    CHECK(debt(r)==10 && debt(r,service+25)==6);
    CHECK(r.send(client,service+25,request(257,kCardStatus))==EAGAIN);
    CHECK(q.tx==before && count(r)==256 && debt(r,service+25)==6);
    r.inject(report(kSlotStatus,onlyTwo,1)); // wrong message
    auto other=answer(1);
    put32(other,12,service+1); r.inject(other);
    CHECK(debt(r)==10 && count(r)==256 && !q.flow_response_consumed);
    r.inject(answer(1)); r.inject(answer(1));
    CHECK(!r.accepted && count(r)==255 && debt(r)==9 && q.flow_response_consumed==1);
    CHECK(r.send(client,service,request(2,kCardStatus))==EAGAIN); // outstanding receipt
    send(r,257);
    CHECK(count(r)==256 && debt(r)==10);
    r.inject(control(6));
    CHECK(debt(r)==0 && count(r)==246 && !r.owner.slot(client,service,257,false));
    r.inject(control(4)); send(r,258);
    r.inject(answer(257));
    CHECK(debt(r)==1 && count(r)==247 && !r.accepted);
    r.inject(answer(258));
    CHECK(!debt(r) && count(r)==246 && r.accepted==1);
    r.inject(control(3));
    CHECK(!count(r) && !r.owner.online() && !debt(r,service+25));
    r.owner.stop();
}

void epochs(Rig &r) {
    r.setup(); r.inject(control(4));
    send(r,1); r.owner.forget(client,service,1);
    CHECK(count(r)==1 && debt(r)==1);
    auto resume=control(7);
    put32(resume,12,service); put32(resume,24,ap); put32(resume,28,client);
    put32(resume,36,peer); put32(resume,40,service);
    r.inject(resume);
    CHECK(!count(r) && !debt(r));
    send(r,2);
    r.inject(answer(1));
    CHECK(count(r)==1 && debt(r)==1 && !r.accepted);
    r.inject(answer(2)); r.inject(answer(2));
    CHECK(!count(r) && !debt(r) && r.accepted==1);
    send(r,3);
    r.inject(control(5)); r.inject(control(4)); send(r,4);
    r.inject(answer(3));
    CHECK(count(r)==1 && debt(r)==1 && r.accepted==1);
    r.inject(answer(4));
    CHECK(!count(r) && !debt(r) && r.accepted==2);
    send(r,5); CHECK(!r.owner.retire(client)); r.step();
    CHECK(!count(r) && !r.owner.slot(client,service,5,false));
    r.inject(answer(5)); CHECK(r.accepted==2);
    r.owner.stop();
}

bool consume(void *ctx,uint32_t local,uint32_t node,uint32_t port,const void *data,uint32_t n) {
    auto &r=*static_cast<Rig *>(ctx);
    const auto *p=static_cast<const uint8_t *>(data);
    const auto tx=u16(p+1);
    CHECK(r.owner.slot(local,port,tx,false)); // retained until accepted
    if (r.block) return false;
    if (tx==2) r.owner.remove(port);
    if (tx==3) pong_modem_qrtr_disconnect(&r.owner.qrtr);
    return Rig::receive(ctx,local,node,port,data,n);
}
void callbacks(Rig &r) {
    r.setup(); r.inject(control(4));
    r.owner.hooks.receive=consume;
    send(r,1); r.block=true;
    r.inject(answer(1));
    CHECK(!count(r) && !debt(r) && !r.accepted && r.owner.slot(client,service,1,false));
    r.block=false; r.inject(answer(1)); r.inject(answer(1));
    CHECK(r.owner.qrtr.flow_response_consumed==1 && r.accepted==1);
    send(r,2); r.inject(answer(2));
    CHECK(!r.owner.endpoint(service) && !r.owner.slot(client,service,2,false));
    r.inject(control(4)); send(r,3);
    const auto before=r.owner.generation;
    r.inject(answer(3));
    CHECK(r.owner.generation!=before && !r.owner.online() && !count(r) && r.accepted==3);
    r.inject(control(2)); r.inject(control(4)); r.inject(answer(3));
    CHECK(r.accepted==3 && r.owner.online());
    r.owner.stop();
}
} // namespace

int main() {
    static Rig a{},b{},c{};
    capacity(a); epochs(b); callbacks(c);
    std::printf("PASS R60 Pong 256 receipts, late and duplicate RX, callback invalidation, %u checks\n",checks);
}
