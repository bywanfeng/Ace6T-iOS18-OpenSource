// SPDX-License-Identifier: BSD-2-Clause-Patent
// Two synthetic volumes and both GLINK directions. Responses must still
// identify the intended bytes when the RAM peer consumes them out of order.
#include "rmtfs-owner-peer.hpp"

namespace fs=plrrmtfs;
static constexpr uint32_t from=0x781;
static Bytes wordField(uint8_t field,uint32_t n) {
    Bytes b(4);
    put32(b,0,n);
    return tlv(field,b);
}
static Bytes datagram(uint16_t tx,uint16_t op,const Bytes &body) {
    auto p=qmi(0,tx,op,body);
    put32(p,12,from);
    put32(p,28,fs::kPort);
    return p;
}
static void checkBatch(bool split,bool varied) {
    auto &r=*new Rig{};
    uint8_t second[2048];
    memset(second,0x42,sizeof second);
    memset(r.synthetic,1,sizeof r.synthetic);
    memset(r.synthetic+512,2,512);
    CHECK(fs::start(r.store,peer,fs::Slot::A,r.dirty,sizeof r.dirty,2)==fs::Status::Ok);
    CHECK(fs::provide(r.store,fs::Slot::Shared,fs::text("modemst1"),r.synthetic,sizeof r.synthetic,sizeof r.synthetic)==fs::Status::Ok);
    CHECK(fs::provide(r.store,fs::Slot::Shared,fs::text("modemst2"),second,sizeof second,sizeof second)==fs::Status::Ok);
    const uint32_t bus=0xffc00000u;
    CHECK(r.server.bind(r.store,{r.window,bus,sizeof r.window,peer,r.store.generation,
        fs::Dedicated|fs::SharedWithPeer|fs::Coherent|fs::Sanitized|fs::ServeRead})==fs::Status::Ok);
    r.setup();
    auto reply=[&](uint16_t tx,unsigned error=0u) {
        auto p=r.take(1);
        CHECK(p.size()>=46 && u32(p.data()+12)==fs::kPort && u32(p.data()+28)==from);
        CHECK(p[32]==2 && u16(p.data()+33)==tx && u16(p.data()+42)==unsigned(error!=0));
        CHECK(u16(p.data()+44)==error);
        return p;
    };
    auto open=[&](uint16_t tx,const char *path) {
        r.inject(datagram(tx,1,tlv(1,Bytes(path,path+strlen(path)))));
        auto a=reply(tx);
        CHECK(a.size()>=53);
        return u32(a.data()+49);
    };
    auto grant=[&](uint16_t tx,uint32_t caller) {
        auto b=wordField(1,caller);
        append(b,wordField(2,1024));
        r.inject(datagram(tx,4,b));
        auto a=reply(tx);
        CHECK(a.size()>=57 && !u32(a.data()+53));
        return u32(a.data()+49);
    };
    auto enqueue=[&](uint16_t tx,uint32_t caller,uint32_t address,unsigned lba) {
        auto b=wordField(1,caller);
        Bytes vec(13);
        vec[0]=1;
        put32(vec,1,lba);
        put32(vec,5,address);
        put32(vec,9,1);
        append(b,tlv(2,{0}));append(b,tlv(3,vec));append(b,tlv(4,{0}));
        auto p=datagram(tx,3,b);
        CHECK(!plr_mpss_glink_send(&r.remote,r.other,p.data(),uint32_t(p.size())));
    };
    const uint32_t a=open(11,"/boot/modem_fs1"),b=open(12,"/boot/modem_fs2");
    const uint32_t left=grant(13,a),right=grant(14,b);
    CHECK(a!=b && left==bus && right==left+1024);
    const uint32_t offset=varied?512:0;
    enqueue(15,a,left,0);
    if (split) { r.step(); reply(15); }
    enqueue(16,b,right+offset,0);
    enqueue(17,a,left,1); // same volume and held range
    enqueue(18,b,left,1); // independent location required for this volume
    r.step();
    if (!split) reply(15);
    reply(16); reply(17,1); reply(18,2);
    const auto gen=r.store.generation;
    fs::ReadReceipt first{},last{};
    CHECK(r.server.readReceipt(peer,from,{gen,a},15,first));
    CHECK(r.server.readReceipt(peer,from,{gen,b},16,last));
    for (unsigned i=0;i<512;++i) CHECK(r.window[1024+offset+i]==0x42);
    CHECK(r.server.peerConsumed(last));
    for (unsigned i=0;i<512;++i) CHECK(r.window[i]==1);
    CHECK(r.server.peerConsumed(first));
    CHECK(!r.server.peerConsumed(last));
    enqueue(19,a,left,1);r.step();reply(19);
    CHECK(!r.store.used && !memcmp(r.synthetic+512,r.window,512));
    r.owner.stop();
    CHECK(!r.server.bound() && !r.store.pool && !r.server.peerConsumed(first));
    delete &r;
}
int main(){
    for (bool a:{false,true}) for (bool b:{false,true}) checkBatch(a,b);
    printf("PASS RMTFS Owner 4 GLINK RAM peer batches, two volumes, reverse consumption, overlapping requests, %u checks\n",checks);
}
