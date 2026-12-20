// SPDX-License-Identifier: BSD-2-Clause-Patent
// In-memory storage regression. Only the test peer confirms that it has
// read the published synthetic sectors. Hardware has no such hook enabled.
#define PLR_RMTFS_TEST_HELPERS_ONLY
#include "../r59/test-rmtfs-qmi.cpp"

static Bytes seq(Bytes q,uint16_t tx){
    q[1]=uint8_t(tx);
    q[2]=uint8_t(tx>>8);
    return q;
}
int main(){
    static Test r{};
    uint8_t second[2048];
    std::memset(second,0x42,sizeof second);
    r.begin();r.source();
    CHECK(provide(r.store,Slot::Shared,text("modemst2"),second,sizeof second,sizeof second)==Status::Ok);
    CHECK(r.server.bind(r.store,r.lease)==Status::Ok && r.server.ready());
    QmiServer other;
    CHECK(other.bind(r.store,r.lease)==Status::Duplicate);
    r.wire.policy=&r.qrtr;
    CHECK(r.qrtr.attach(r.wire,r.server,epoch) && !r.qrtr.poll(epoch));
    QrtrService<Wire> duplicate;
    CHECK(!duplicate.attach(r.wire,r.server,epoch));
    CHECK(!r.raw(open1));
    const auto a=r.roundtrip(open1), b=r.roundtrip(open2);
    const auto busA=r.roundtrip(allocate(a,11*sector+1));
    const auto busB=r.roundtrip(allocate(b,2*sector));
    CHECK(busA==token && busB==busA+12*sector);
    r.roundtrip(allocate(a,13*sector),1);
    r.roundtrip(allocate(b,kLeaseBytes),1);
    r.roundtrip(io(a,0,{{0,busB,1}}),2);
    r.roundtrip(io(b,0,{{0,busA,1}}),2);
    const uint32_t gen=r.store.generation;
    const auto receipt=[&](uint32_t id,uint16_t tx,ReadReceipt &rec) {
        return r.server.readReceipt(peer,port,{gen,id},tx,rec);
    };
    auto first=seq(io(a,0,{{0,busA,2},{2,busA+2048,1}}),101);
    auto next=seq(io(b,0,{{0,busB,1}}),102);
    ReadReceipt held{},last{};
    CHECK(r.receive(first) && !r.receive(first));
    CHECK(r.window[0]==1 && r.window[1023]==2 && r.window[2048]==3);
    r.wire.trade=EAGAIN;
    for (unsigned k=0;k<16;++k) CHECK(r.qrtr.poll(epoch)==EAGAIN && !receipt(a,101,held));
    CHECK(r.receive(next) && !receipt(b,102,last));
    CHECK(r.window[0]==1 && r.window[12*sector]==0x42);
    r.wire.trade=0;
    const unsigned sent=r.wire.sent;
    CHECK(!r.qrtr.poll(epoch) && r.wire.sent==sent+2);
    CHECK(receipt(a,101,held) && receipt(b,102,last));
    CHECK(!receipt(a,102,last) && !receipt(b,101,last));
    CHECK(!r.server.readReceipt(peer,port+1,{gen,a},101,last));
    CHECK(!r.server.readReceipt(peer,port,{gen+1,a},101,last));
    CHECK(r.window[0]==1 && r.window[12*sector]==0x42);
    CHECK(r.server.peerConsumed(last));
    r.roundtrip(allocate(a,12*sector),1);
    r.roundtrip(request(2,caller(a)),1);
    r.roundtrip(seq(io(a,0,{{1,busA+1024,1}}),101),1);
    r.roundtrip(seq(io(a,0,{{8,busA+1024,1},{9,busA+512,1}}),103),1);
    r.roundtrip(seq(io(a,1,{{2,busA+2048,1}}),104),1);
    CHECK(r.window[0]==1 && r.window[1024]==0 && r.window[2048]==3 && !r.store.used);
    CHECK(r.server.peerConsumed(held) && !r.server.peerConsumed(held));
    r.roundtrip(first);
    ReadReceipt repeat{};
    CHECK(receipt(a,101,repeat) && repeat.serial!=held.serial && !r.server.peerConsumed(held));
    CHECK(r.window[0]==1 && r.window[1023]==2 && r.window[2048]==3);
    CHECK(r.server.peerConsumed(repeat));
    std::memset(r.window,0xb2,sector);
    r.roundtrip(io(a,1,{{1,busA,1}}));
    CHECK(r.store.used==1 && r.pool[0]==0xb2 && !std::memcmp(r.base,r.original,sizeof r.base));
    std::memset(r.window,0,10*sector);
    for(unsigned i=0;i<8;++i) CHECK(r.receive(seq(io(a,0,{{i,busA+512*i,1}}),uint16_t(200+i))));
    const auto ninth=seq(io(a,0,{{8,busA+4096,1}}),208);
    CHECK(!r.receive(ninth) && r.window[4096]==0);
    CHECK(!r.qrtr.poll(epoch));
    r.roundtrip(ninth,1);
    CHECK(!receipt(a,208,repeat) && !r.window[4096]);
    for (unsigned i=8;i--;) {
        ReadReceipt slot{};
        CHECK(r.window[512*i]==(i==1?0xb2:i+1));
        CHECK(receipt(a,uint16_t(200+i),slot) && r.server.peerConsumed(slot));
    }
    r.roundtrip(ninth);
    CHECK(r.window[4096]==9 && receipt(a,208,held));
    r.qrtr.remove(port);
    CHECK(!r.store.openCount && !r.server.peerConsumed(held));
    const auto fresh=r.roundtrip(open1);
    CHECK(fresh!=a && r.roundtrip(allocate(fresh,2*sector))>=busB+2*sector);
    r.roundtrip(io(fresh,0,{{0,busA,1}}),2);
    CHECK(r.window[4096]==9);
    r.qrtr.shutdown();
    CHECK(!r.store.pool && !r.server.bound() && !r.server.peerConsumed(held));
    r.startService();
    CHECK(r.qrtr.attach(r.wire,r.server,epoch+1) && !r.server.peerConsumed(held));
    CHECK(r.qrtr.poll(epoch)==ENETDOWN && !r.server.bound());
    std::printf("PASS RMTFS RAM grants, write/read, overlap, backpressure, teardown and slot limits, %u checks\n",checks);
}
