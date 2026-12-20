// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host only. Synthetic bytes, private RAM and a peer-visible numeric token.
#include "PlrRmtfsQrtr.hpp"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

using namespace plrrmtfs;
using Bytes = std::vector<uint8_t>;
static unsigned checks;
#define CHECK(x) do { ++checks; if (!(x)) { std::fprintf(stderr,"RMTFS test line %d\n",__LINE__); std::abort(); } } while (0)

static constexpr uint32_t peer=3, port=150, token=0xffc00000u, epoch=61;
static constexpr uint32_t required=Dedicated|SharedWithPeer|Coherent|Sanitized;
static constexpr uint32_t permissions=required|ServeRead|ServeWrite;
static constexpr auto sector=kSector;
static void put(Bytes &b,uint64_t n,unsigned size) {
    for (unsigned i=0;i<size;++i) b.push_back(uint8_t(n >> (8*i)));
}
static uint32_t get(const Bytes &b,size_t i,unsigned size=4) {
    uint32_t n=0;
    for (unsigned j=0;j<size;++j) n |= uint32_t(b.at(i+j)) << (8*j);
    return n;
}
static void append(Bytes &b,const Bytes &v) { b.insert(b.end(),v.begin(),v.end()); }
static Bytes number(uint32_t n) { Bytes b; put(b,n,4); return b; }
static Bytes field(uint8_t type,const Bytes &v) {
    Bytes b{type}; put(b,v.size(),2); append(b,v); return b;
}
static Bytes request(uint16_t id,const Bytes &body,uint16_t tx=0xabcd) {
    Bytes b{0}; put(b,tx,2); put(b,id,2); put(b,body.size(),2); append(b,body); return b;
}
static Bytes path(const char *s,bool nul=false) {
    return request(1,field(1,Bytes(s,s+std::strlen(s)+unsigned(nul))));
}
static Bytes caller(uint32_t h) {return field(1,number(h));}
static Bytes allocate(uint32_t h,uint32_t size) {
    auto b=field(2,number(size)); append(b,caller(h)); return request(4,b);
}
struct Part {uint32_t lba,address,sectors;};
static Bytes io(uint32_t h,uint8_t dir,std::initializer_list<Part> parts,uint8_t force=0) {
    Bytes b=field(4,{force}), list{uint8_t(parts.size())};
    for(auto v:parts) { put(list,v.lba,4); put(list,v.address,4); put(list,v.sectors,4); }
    append(b,field(3,list)); append(b,caller(h)); append(b,field(2,{dir}));
    return request(3,b);
}
static const auto open1=path("/boot/modem_fs1");
static const auto open2=path("/boot/modem_fs2");
struct Wire {
    int trade{},publish{},withdraw{};
    unsigned sent{},announced{},retired{};
    Bytes frame;
    QrtrService<Wire> *policy{};
    int announce(uint32_t s,uint32_t i,uint32_t p) {
        CHECK(s==14 && i==1 && p==0x102); ++announced; return publish;
    }
    int send(uint32_t src,uint32_t node,uint32_t dst,const void *p,uint32_t n) {
        CHECK(src==0x102 && node==peer && dst==port && n<=kReplyBytes && n>=14);
        auto *data=static_cast<const uint8_t*>(p);
        auto fake=Bytes(data,data+n); fake[0] ^= 1;
        CHECK(!policy->allow(kService,src,node,dst,fake.data(),n));
        CHECK(!policy->allow(kService,src,node,dst+1,p,n));
        CHECK(policy->allow(kService,src,node,dst,p,n));
        CHECK(!policy->allow(kService,src,node,dst,p,n));
        if(trade) return trade;
        frame.assign(data,data+n); ++sent; return 0;
    }
    int retire(uint32_t p) { CHECK(p==kPort); ++retired; return withdraw; }
};
struct Test {
    Store store{};
    QmiServer server;
    Wire wire;
    QrtrService<Wire> qrtr;
    uint8_t base[16*sector], original[16*sector], pool[2*sector];
    alignas(4096) uint8_t window[kLeaseBytes];
    Lease lease{};
    uint8_t reply[kReplyBytes+1];
    void begin() {
        for (size_t i=0;i<sizeof original;++i) base[i]=original[i]=uint8_t((i/sector)+1);
        std::memset(window,0,sizeof window);
        CHECK(start(store,peer,Slot::A,pool,sizeof pool,2)==Status::Ok);
        lease={window,token,sizeof window,peer,store.generation,permissions};
    }
    void source() {
        CHECK(provide(store,Slot::Shared,text("modemst1"),base,sizeof base,sizeof base)==Status::Ok);
    }
    void startService(uint32_t rights=permissions) {
        begin(); source(); lease.permissions=rights;
        CHECK(server.bind(store,lease)==Status::Ok && server.ready());
    }
    size_t raw(const Bytes &b,size_t cap=kReplyBytes) {
        return server.answer(peer,store.generation,b.data(),b.size(),reply,cap);
    }
    static uint32_t verify(const Bytes &b,const Bytes &r,unsigned err=0) {
        CHECK(r.size()>=14 && r.size()<=kReplyBytes && r[0]==2 && get(r,1)==get(b,1));
        CHECK(get(r,5,2)==r.size()-7 && r[7]==2 && get(r,8,2)==4);
        CHECK(get(r,10,2)==unsigned(err!=0) && get(r,12,2)==err);
        const unsigned id=get(b,3,2);
        const unsigned n=err?0:id==1?4:id==4?8:id==5?1:0;
        CHECK(r.size()==(n?17+n:14));
        if(!n) return 0;
        CHECK(r[14]==16 && get(r,15,2)==n);
        if(n==8) CHECK(!get(r,21));
        return get(r,17,n==1?1:4);
    }
    uint32_t answer(const Bytes &b,unsigned err=0) {
        std::fill_n(reply,sizeof reply,0xa5);
        const auto n=raw(b);
        CHECK(reply[kReplyBytes]==0xa5);
        return verify(b,Bytes(reply,reply+n),err);
    }
    bool receive(const Bytes &b,uint32_t g=epoch) {
        return qrtr.receive(g,kPort,peer,port,b.data(),uint32_t(b.size()));
    }
    uint32_t roundtrip(const Bytes &b,unsigned err=0) {
        const unsigned prior=wire.sent;
        CHECK(receive(b) && qrtr.poll(epoch)==0 && wire.sent==prior+1);
        return verify(b,wire.frame,err);
    }
    void binding() {
        wire.policy=&qrtr;
        CHECK(!raw(open1) && !qrtr.attach(wire,server,epoch));
        CHECK(server.bind(store,lease)==Status::NotReady);
        begin();
        for(unsigned bit=0;bit<4;++bit) {
            auto l=lease; l.permissions&=~(1u<<bit);
            CHECK(server.bind(store,l)==Status::NotReady);
        }
        auto l=lease; l.permissions=required;
        CHECK(server.bind(store,l)==Status::NotReady);
        l=lease; l.permissions|=0x80000000;
        CHECK(server.bind(store,l)==Status::NotReady);
        for(uint64_t bad : {0ull,1ull,4097ull,0xffc01000ull,1ull<<32,~0ull}) {
            l=lease; l.bus=bad;
            CHECK(server.bind(store,l)==Status::Bounds);
        }
        l=lease; ++l.generation; CHECK(server.bind(store,l)==Status::Stale);
        l=lease; ++l.node; CHECK(server.bind(store,l)==Status::WrongNode);
        l=lease; --l.bytes; CHECK(server.bind(store,l)==Status::Bounds);
        l=lease; l.mapped=nullptr; CHECK(server.bind(store,l)==Status::Bounds);
        l=lease; l.mapped=pool; CHECK(server.bind(store,l)==Status::Overlap);
        CHECK(server.bind(store,lease)==Status::Ok && !server.ready());
        CHECK(!qrtr.attach(wire,server,epoch));
        answer(open1,1); CHECK(!store.openCount);
        server.shutdown();
        startService();
        CHECK(server.bind(store,lease)==Status::Duplicate);
        answer(open2,1); answer(path("/boot/../modem_fs1"),1);
        answer(path(""),2);
        answer(request(1,field(1,{0,0})),2);
        answer(request(6,caller(1)),1);
        const auto active=store.generation;
        CHECK(!server.answer(peer+1,active,open1.data(),open1.size(),reply,sizeof reply));
        CHECK(!server.answer(peer,active-1,open1.data(),open1.size(),reply,sizeof reply));
        CHECK(!server.answer(peer,active,open1.data(),open1.size(),window,sizeof window));
        CHECK(!server.answer(peer,active,open1.data(),open1.size(),pool,sizeof pool));
        CHECK(!server.answer(peer,active,open1.data(),open1.size(),base,sizeof base));
        CHECK(!server.answer(peer,active,window,open1.size(),reply,sizeof reply));
        auto alias=open1; alias.resize(64);
        CHECK(!server.answer(peer,active,alias.data(),open1.size(),alias.data(),alias.size()));
        CHECK(!raw(open1,24) && !server.answer(peer,active,nullptr,8,reply,sizeof reply));
        for (auto f : {open1,allocate(1,512),io(1,1,{{0,token,1}})}) {
            for(size_t n=0;n<f.size();++n) {
                auto b=Bytes(f.begin(),f.begin()+n);
                CHECK(!raw(b));
                if(n>=7) {
                    b[5]=uint8_t(n-7); b[6]=0;
                    answer(b,2);
                }
            }
            f[0]=2; CHECK(!raw(f));
            f[0]=4; CHECK(!raw(f));
        }
        auto dup=caller(1); append(dup,caller(1));
        answer(request(2,dup),2);
        answer(request(1,field(1,Bytes(257,0))),2);
        answer(request(1,field(2,number(1))),2);
        CHECK(!store.openCount && !store.used);
        server.shutdown();
    }
    void storage() {
        startService();
        CHECK(!qrtr.attach(wire,server,0) && qrtr.attach(wire,server,epoch));
        CHECK(!qrtr.attach(wire,server,epoch) && !receive(open1));
        wire.publish=EAGAIN;
        CHECK(qrtr.poll(epoch)==EAGAIN && !receive(open1));
        wire.publish=0;
        CHECK(qrtr.poll(epoch)==0 && wire.announced==2);
        CHECK(!qrtr.receive(epoch,kPort+1,peer,port,open1.data(),uint32_t(open1.size())));
        CHECK(!qrtr.receive(epoch,kPort,peer+1,port,open1.data(),uint32_t(open1.size())));
        CHECK(!qrtr.receive(epoch,kPort,peer,0,open1.data(),uint32_t(open1.size())));
        CHECK(!qrtr.receive(epoch,kPort,peer,0xfffffffeu,open1.data(),uint32_t(open1.size())));
        CHECK(receive(open1) && !receive(open1) && store.openCount==1);
        wire.trade=EAGAIN;
        CHECK(qrtr.poll(epoch)==EAGAIN && !wire.sent && !receive(open1));
        wire.trade=0;
        CHECK(!qrtr.poll(epoch) && wire.sent==1);
        const auto h=verify(open1,wire.frame);
        CHECK(h && roundtrip(path("/boot/modem_fs1",true))==h);
        CHECK(!qrtr.allow(kService,kPort,peer,port,wire.frame.data(),uint32_t(wire.frame.size())));
        CHECK(qrtr.receive(epoch,kPort,peer,port+1,open1.data(),uint32_t(open1.size())));
        const auto steal=request(2,caller(h),2);
        CHECK(qrtr.receive(epoch,kPort,peer,port+1,steal.data(),uint32_t(steal.size())));
        CHECK(receive(request(5,caller(h))) && store.openCount==1);
        qrtr.remove(port+1);
        CHECK(qrtr.poll(epoch)==0 && wire.sent==3 && store.openCount==1);
        roundtrip(io(h,0,{{0,token,1}}),1);
        CHECK(roundtrip(request(5,caller(h)))==1);
        roundtrip(allocate(h,0),2); roundtrip(allocate(h,kLeaseBytes+1),2);
        CHECK(roundtrip(allocate(h,sector))==token);
        roundtrip(io(h,0,{{0,token+512,1}}),2);
        CHECK(roundtrip(allocate(h,kLeaseBytes))==token);
        roundtrip(io(h,0,{{1,token,1},{2,0xfffffe00u,1}}));
        CHECK(window[0]==2 && window[sector-1]==2 && window[kLeaseBytes-1]==3);
        ReadReceipt read{};
        CHECK(server.readReceipt(peer,port,{store.generation,h},0xabcd,read));
        CHECK(server.peerConsumed(read) && !server.peerConsumed(read));
        CHECK(roundtrip(request(5,caller(h)))==0);
        roundtrip(io(h,0,{{0,token-512,1}}),2);
        roundtrip(io(h,0,{{0,token+1,1}}),2);
        roundtrip(io(h,0,{{0,0xfffffe00u,2}}),2);
        roundtrip(io(h,0,{{0,token,0}}),2);
        roundtrip(io(h,0,{{0,token,0xffffffffu}}),2);
        roundtrip(io(h,0,{{0,token,1},{16,token+512,1}}),2);
        roundtrip(io(h,0,{{0,token,1},{2,token,1}}),1);
        roundtrip(io(h,0,{}),2);
        roundtrip(io(h,2,{{0,token,1}}),2);
        roundtrip(io(h,1,{{0,token,1}},2),2);
        roundtrip(io(h,1,{{0,token,1}},1),1);
        CHECK(window[0]==2 && !store.used);
        std::memset(window,0x6a,sector);
        roundtrip(io(h,1,{{4,token,1},{4,token+512,1}}),1);
        CHECK(!store.used);
        roundtrip(io(h,1,{{4,token,1}}));
        CHECK(store.used==1 && pool[0]==0x6a);
        std::memset(window,0x7a,sector);
        roundtrip(io(h,1,{{4,token,1},{5,token,2}}),1);
        CHECK(store.used==1 && pool[0]==0x6a && !std::memcmp(base,original,sizeof base));
        roundtrip(request(2,caller(h)));
        roundtrip(request(2,caller(h)),1);
        const auto next=roundtrip(open1);
        CHECK(next!=h);
        roundtrip(io(next,0,{{4,token,1}}),1);
        CHECK(roundtrip(allocate(next,sector))==token);
        roundtrip(io(next,0,{{4,token,1}}));
        CHECK(window[0]==0x6a && window[511]==0x6a);
        for(unsigned i=0;i<8;++i) CHECK(receive(request(5,caller(next),uint16_t(i+1))));
        CHECK(!receive(request(2,caller(next),9)) && store.openCount==1);
        const auto prior=wire.sent;
        CHECK(!qrtr.poll(epoch) && wire.sent==prior+8);
        CHECK(receive(request(5,caller(next))));
        CHECK(qrtr.poll(epoch+1)==ENETDOWN && !store.pool && !server.bound() && !store.used &&
              !pool[0] && !pool[sector-1] && wire.sent==prior+8);
        const auto old=lease;
        begin(); source();
        CHECK(server.bind(store,old)==Status::Stale);
        CHECK(server.bind(store,lease)==Status::Ok);
        CHECK(!server.answer(peer,old.generation,open1.data(),open1.size(),reply,sizeof reply));
        CHECK(qrtr.attach(wire,server,epoch) && !qrtr.poll(epoch));
        const auto last=roundtrip(open1);
        CHECK(last!=next);
        roundtrip(io(next,1,{{0,token,1}}),1);
        const auto before=wire.sent;
        CHECK(receive(request(5,caller(last))));
        qrtr.remove(port);
        CHECK(!qrtr.poll(epoch) && wire.sent==before && !store.openCount);
        CHECK(roundtrip(open1)!=last);
        roundtrip(request(5,caller(last)),1);
        wire.withdraw=EAGAIN;
        CHECK(qrtr.retire(epoch)==EAGAIN && !receive(open1));
        wire.withdraw=0;
        CHECK(!qrtr.retire(epoch) && !server.bound() && wire.retired==2);
    }
    void denied() {
        for (uint32_t flag : {ServeRead,ServeWrite}) {
            startService(required|flag);
            const auto h=answer(open1);
            CHECK(answer(allocate(h,sector))==token);
            answer(io(h,0,{{0,token,1}}),flag==ServeRead?0:1);
            answer(io(h,1,{{0,token,1}}),flag==ServeWrite?0:1);
            CHECK(store.used==unsigned(flag==ServeWrite));
            server.shutdown();
        }
        startService();
        CHECK(qrtr.attach(wire,server,epoch));
        wire.publish=EIO;
        CHECK(qrtr.poll(epoch)==EIO && !server.bound() && !store.pool);
        wire.publish=0;
        startService();
        CHECK(qrtr.attach(wire,server,epoch) && !qrtr.poll(epoch) && receive(open1));
        wire.trade=EIO;
        CHECK(qrtr.poll(epoch)==EIO && !server.bound() && !store.pool);
        CHECK(!std::memcmp(base,original,sizeof base));
    }
};
#ifndef PLR_RMTFS_TEST_HELPERS_ONLY
int main() {
    static Test t{};
    t.binding(); t.storage(); t.denied();
    std::printf("PASS RMTFS QMI %u checks, %u RAM replies, decoder %zu B, QRTR %zu B, no hardware\n",
                checks,t.wire.sent,sizeof(QmiServer),sizeof(QrtrService<Wire>));
}
#endif
