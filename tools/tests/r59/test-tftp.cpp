// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "PlrMpssTftp.hpp"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <sys/mman.h>
#ifdef __APPLE__
#include <CommonCrypto/CommonDigest.h>
#else
#include <openssl/sha.h>
#endif

using plrmpss::Tftp;
using Bytes = std::vector<uint8_t>;
static unsigned checks, roundTrips, verified, qrtrGrants, qrtrResumes, qrtrBlocked, qrtrFiles, qrtrBytes;
#define CHECK(expr) do { ++checks; if (!(expr)) { std::fprintf(stderr,"TFTP line %d\n",__LINE__); std::exit(1); } } while (0)
constexpr uint32_t Peer = 13, Remote = 0x905, Local = Tftp::V1;
static bool hashFile(const uint8_t *p, size_t n, uint8_t *d) {
#ifdef __APPLE__
    return n <= UINT32_MAX && CC_SHA256(p, static_cast<CC_LONG>(n), d) == d;
#else
    return SHA256(p, n, d) == d;
#endif
}
static Bytes files[plrmcfg::kCount];
static plrmcfg::Field catalog[plrmcfg::kCount];
static Bytes request(unsigned id = 0, std::vector<std::string> opts = {}) {
    Bytes q{0,1};
    auto add = [&](const std::string &s){ q.insert(q.end(), s.begin(), s.end()); q.push_back(0); };
    add(std::string(plrmcfg::kRoot) + plrmcfg::kFiles[id].relative);
    add("octet");
    for (auto &s : opts) add(s);
    return q;
}
static Bytes ack(unsigned n) { return {0,4,uint8_t(n >> 8),uint8_t(n)}; }
static unsigned num(const Bytes &bytes, unsigned index = 0) {
    CHECK(bytes.size() >= index + 2);
    return (unsigned(bytes[index]) << 8) | bytes[index+1];
}
struct Packet { uint32_t local, port; Bytes data; };
struct Wire {
    Tftp *policy = nullptr;
    std::vector<Packet> tx;
    unsigned v1 = 0, v3 = 0, retired = 0;
    int publishError = 0, sendError = 0, retireError = 0;
    int announce(uint32_t service, uint32_t instance, uint32_t local) {
        CHECK(service == 4096);
        if (publishError) return publishError;
        if (instance == 1 && local == Tftp::V1) ++v1;
        else if (instance == 3 && local == Tftp::V3) ++v3;
        else CHECK(false);
        return 0;
    }
    int send(uint32_t local, uint32_t node, uint32_t port, const void *data, uint32_t n) {
        CHECK(node == Peer && port >= Remote && n >= 4 && n <= 4004);
        if (sendError) return sendError;
        const uint8_t *p = static_cast<const uint8_t *>(data);
        Bytes copy(p,p+n);
        copy.back() ^= 1;
        CHECK(!policy->allow(4096, local, node, port, copy.data(), n));
        copy.back() ^= 1;
        CHECK(!policy->allow(14, local, node, port, data, n));
        CHECK(!policy->allow(4096, local+1, node, port, data, n));
        CHECK(!policy->allow(4096, local, node+1, port, data, n));
        CHECK(!policy->allow(4096, local, node, port+1, data, n));
        CHECK(!policy->allow(4096, local, node, port, data, n-1));
        CHECK(policy->allow(4096, local, node, port, copy.data(), n));
        CHECK(!policy->allow(4096, local, node, port, copy.data(), n));
        tx.push_back({local,port,copy});
        return 0;
    }
    int retire(uint32_t local) {
        CHECK(local >= Tftp::First && local < Tftp::First + Tftp::Slots);
        if (retireError) return retireError;
        ++retired;
        return 0;
    }
};
struct Host {
    Wire w{};
    Tftp t{};
    Host() { w.policy = &t; }
    uint64_t now = 1ULL << 36;
    void start(bool alt = false) {
        CHECK(t.bind(catalog, plrmcfg::kCount, hashFile));
        CHECK(!t.start(w, 0xfffffffe));
        w.publishError = EAGAIN;
        CHECK(!t.start(w, Peer));
        w.publishError = 0;
        CHECK(t.start(w, Peer, alt));
        CHECK(t.start(w, Peer, alt));
        CHECK(!t.start(w, Peer + 1, alt));
        CHECK(w.v1 == 1 && w.v3 == unsigned(alt));
        CHECK(!t.bind(catalog, plrmcfg::kCount, hashFile));
        step();
    }
    void inject(uint32_t local, const Bytes &payload, uint32_t port = Remote, uint32_t node = Peer) {
        const auto before = w.tx.size();
        CHECK(Tftp::receive(&t, local, node, port, payload.data(), uint32_t(payload.size())));
        CHECK(before == w.tx.size());
    }
    void step(unsigned ms = 1) { now += ms; CHECK(t.poll(w, now)); }
    Packet one() {
        CHECK(w.tx.size() == 1);
        Packet sent = w.tx.front();
        w.tx.clear();
        return sent;
    }
    Packet send(uint32_t local, const Bytes &p, uint32_t port = Remote) {
        inject(local,p,port); step(); return one();
    }
};
static void unbound() {
    Host h;
    CHECK(!h.t.start(h.w, Peer) && !h.t.poll(h.w, 5));
    CHECK(!h.t.bind(nullptr, 5, hashFile) && !h.t.bind(catalog, 4, hashFile));
    CHECK(!h.t.bind(catalog, 5, nullptr) && !h.t.bind(catalog, 5, hashFile));
    CHECK(!Tftp::receive(nullptr, Local, Peer, Remote, nullptr, 0));
    CHECK(!Tftp::receive(&h.t, 13, Peer, Remote, nullptr, 0));
    for (unsigned i = 0; i < plrmcfg::kCount; ++i) {
        auto q = request(i);
        for (size_t j = 0; j <= q.size(); ++j)
            CHECK(Tftp::receive(&h.t, Local, Peer, Remote, q.data(), uint32_t(j)));
    }
    CHECK(!h.w.v1 && h.w.tx.empty());
    // A buffer with valid size and wrong content must never unlock the service.
    Bytes wrong(plrmcfg::kFiles[0].bytes, 0);
    catalog[0] = {wrong.data(), wrong.size()};
    CHECK(!h.t.bind(catalog, 5, hashFile));
    catalog[0] = {};
    h.t.unbind();
}
static void roundTrip(unsigned index, unsigned block, unsigned off, unsigned n) {
    Host h;
    h.start(true);
    const auto &file = files[index];
    const bool options = block != 512 || off || n != file.size();
    const auto ask = options ? request(index, {"blksize",std::to_string(block), "tsize","0",
        "seek",std::to_string(off),"rsize",std::to_string(n),"wsize","10","timeoutms","2000"}) : request(index);
    Packet frame = h.send(options ? Tftp::V3 : Local, ask);
    const uint32_t tid = frame.local;
    CHECK(tid >= Tftp::First && tid < Tftp::First + 4);
    if (options) {
        Bytes expected{0,6};
        auto add = [&](const std::string &value) { expected.insert(expected.end(),value.begin(),value.end()); expected.push_back(0); };
        block = block > 4000 ? 4000 : block;
        add("blksize"); add(std::to_string(block)); add("tsize"); add(std::to_string(file.size()));
        add("seek"); add(std::to_string(off)); add("rsize"); add(std::to_string(n));
        add("wsize"); add("1"); add("timeoutms"); add("2000");
        CHECK(frame.data == expected);
        frame = h.send(tid,ack(0));
    }
    unsigned done = 0, number = 1;
    for (;;) {
        CHECK(frame.local == tid && frame.port == Remote);
        CHECK(num(frame.data) == 3 && num(frame.data,2) == number);
        const unsigned bytes = unsigned(frame.data.size() - 4);
        CHECK(bytes <= block && bytes <= n - done);
        CHECK(!std::memcmp(frame.data.data()+4, file.data()+off+done, bytes));
        done += bytes;
        h.inject(tid, ack(number++)); h.step();
        if (bytes < block) break;
        frame = h.one();
    }
    CHECK(number - 1 == n / block + 1 && done == n);
    CHECK(h.t.stats.complete == 1 && h.t.stats.acknowledged == n && h.w.retired == 1 && h.w.tx.empty());
    ++roundTrips;
    verified += done;
    h.t.unbind();
}
static void retransmits() {
    Host h;
    h.start();
    h.w.sendError = EAGAIN;
    h.inject(Local, request()); h.step();
    h.inject(Tftp::First,ack(1)); h.step();
    CHECK(h.w.tx.empty() && h.t.stats.busy == 2 && !h.t.stats.acknowledged);
    h.w.sendError = 0; h.step();
    Packet first = h.one();
    const auto tid = first.local;
    CHECK(num(first.data,2) == 1);
    h.step(999); CHECK(h.w.tx.empty());
    h.step(1); CHECK(h.one().data == first.data);
    CHECK(h.send(Local,request()).data == first.data && h.t.stats.started == 1);
    CHECK(!h.t.poll(h.w, h.now - 1));
    h.inject(tid,ack(1)); h.inject(tid,ack(1)); h.inject(tid,ack(2)); h.step();
    CHECK(num(h.one().data,2) == 2 && h.t.stats.acknowledged == 512);
    h.inject(tid,ack(1)); h.step(); CHECK(h.w.tx.empty());
    h.step(1000); CHECK(num(h.one().data,2) == 2);
    h.step(1000); h.step(1000); h.step(1000); CHECK(h.w.tx.size() == 3);
    h.step(1000); CHECK(h.t.stats.timeout == 1 && h.w.retired == 1 && !h.t.stats.complete);
    h.w.tx.clear();
    auto oack = h.send(Local, request(0, {"tsize","0"}));
    CHECK(num(oack.data) == 6 && oack.local != tid);
    h.step(1000); CHECK(h.one().data == oack.data);
    h.inject(oack.local,{0,5,0,0,0}); h.step();
    CHECK(h.t.stats.aborted == 1 && h.w.retired == 2);
    h.t.offline(); h.inject(oack.local,ack(0));
    CHECK(!h.t.poll(h.w,h.now) && h.w.tx.empty());
}
static void failures() {
    Host h;
    h.start();
    h.inject(Local,request(),Remote,Peer+1); h.inject(Tftp::V3,request()); h.step();
    CHECK(h.w.tx.empty());
    auto bad = request();
    bad[1] = 2;
    auto error = h.send(Local,bad); CHECK(num(error.data) == 5 && num(error.data,2) == 2);
    bad[1] = 1; bad[2] = '.';
    CHECK(num(h.send(Local,bad).data,2) == 1);
    CHECK(num(h.send(Local,request(2,{"seek","999999999"})).data,2) == 8);
    CHECK(num(h.send(Local,{0,1,0,0}).data,2) == 4);
    CHECK(num(h.send(Local,{0,3}).data,2) == 2);
    files[0][0] ^= 1;
    CHECK(num(h.send(Local,request(0)).data,2) == 2 && !h.t.stats.started);
    files[0][0] ^= 1;
    const auto tid = h.send(Local,request()).local;
    CHECK(num(h.send(tid,ack(1),Remote+1).data,2) == 5);
    CHECK(num(h.send(tid,{0,3,0,1}).data,2) == 2);
    h.inject(tid,ack(1),Remote,Peer+1); h.step();
    CHECK(h.t.stats.acknowledged == 0);
    h.inject(tid,ack(1)); h.w.sendError = EINVAL; h.step();
    CHECK(h.t.stats.errors == 1 && h.w.tx.empty());
    h.w.sendError = 0; h.w.retireError = EAGAIN; h.step();
    CHECK(!h.w.retired);
    h.w.retireError = 0; h.step();
    CHECK(h.w.retired == 1);
    h.w.sendError = EAGAIN; h.inject(Local, request()); h.step(); h.step(35000);
    CHECK(h.t.stats.timeout == 1 && h.w.retired == 2);
    h.w.sendError = 0;
    const auto tid2 = h.send(Local,request()).local;
    h.w.retireError = EIO;
    h.inject(tid2,{0,5,0,1,0});
    CHECK(!h.t.poll(h.w,++h.now));
    CHECK(!h.t.poll(h.w,++h.now));
    h.t.unbind();
}
static void concurrency() {
    Host h; h.start();
    for (unsigned i = 0; i < 4; ++i) h.inject(Local,request(i),Remote+i);
    h.step();
    CHECK(h.w.tx.size() == 4 && h.t.stats.started == 4);
    for (unsigned i = 0; i < 4; ++i) {
        CHECK(h.w.tx[i].port == Remote+i && h.w.tx[i].local == Tftp::First + i);
        CHECK(!std::memcmp(h.w.tx[i].data.data()+4,files[i].data(),512));
    }
    h.w.tx.clear();
    CHECK(num(h.send(Local,request(4),Remote+4).data) == 5);
    for (unsigned i = 0; i < Tftp::Depth + 1; ++i) h.inject(Tftp::First,ack(1));
    h.step();
    CHECK(h.t.stats.dropped >= Tftp::Depth && h.w.tx.size() == 1);
    h.t.offline();
    h.w.tx.clear();
    CHECK(h.t.start(h.w,Peer));
    h.step();
    CHECK(h.w.tx.empty());
    h.t.unbind();
}
static void disconnect() {
    Host h;
    Bytes packed;
    for (const auto &file : files) packed.insert(packed.end(),file.begin(),file.end());
    CHECK(!h.t.bindPacked(nullptr, packed.size(), hashFile));
    CHECK(!h.t.bindPacked(packed.data(), packed.size() - 1, hashFile));
    CHECK(!h.t.bindPacked(packed.data(), SIZE_MAX, hashFile));
    packed.back() ^= 1;
    CHECK(!h.t.bindPacked(packed.data(), packed.size(), hashFile));
    packed.back() ^= 1;
    CHECK(h.t.bindPacked(packed.data(), packed.size(), hashFile));
    CHECK(h.t.start(h.w,Peer));
    auto tid = h.send(Local,request()).local;
    h.inject(tid,ack(1));
    h.inject(Local,request(1),Remote+1);
    h.inject(Local,request(2));
    h.t.remove(Remote);
    h.step();
    CHECK(h.one().port == Remote+1);
    CHECK(h.t.stats.aborted == 1 && h.w.retired == 1 && !h.t.stats.acknowledged);
    h.t.unbind();
}
static uint8_t *oemData = nullptr;
static unsigned oemHashes = 0, oemBlocks = 0, blocked = 0;
static bool countedHash(const uint8_t *p, size_t n, uint8_t *d) {
    if (n == Tftp::OemBytes) ++oemHashes;
    return hashFile(p,n,d);
}
static Bytes oemRRQ(const std::vector<std::string> &opts = {}, const std::string &name = Tftp::OemPath) {
    Bytes q{0,1};
    auto add = [&](const std::string &s){ q.insert(q.end(), s.begin(), s.end()); q.push_back(0); };
    add(name); add("octet");
    for (auto &s : opts) add(s);
    return q;
}
static void oemChecks() {
    constexpr auto size = Tftp::OemBytes;
    Host h;
    CHECK(!h.t.bindOem(oemData,size));
    CHECK(h.t.bind(catalog,plrmcfg::kCount,countedHash));
    CHECK(h.t.start(h.w,Peer));
    CHECK(num(h.send(Local,oemRRQ()).data,2) == 1);
    CHECK(!h.t.bindOem(oemData,size));
    h.t.offline();
    CHECK(!h.t.bindOem(nullptr,size));
    CHECK(!h.t.bindOem(oemData,size-1));
    CHECK(!h.t.bindOem(oemData,size+1));
    CHECK(!h.t.bindOem(reinterpret_cast<uint8_t *>(UINTPTR_MAX - 7),size));
    CHECK(!oemHashes);
    oemData[size-1] ^= 1;
    CHECK(!h.t.bindOem(oemData,size));
    oemData[size-1] ^= 1;
    CHECK(mprotect(oemData,size,PROT_READ) == 0);
    CHECK(h.t.bindOem(oemData,size));
    CHECK(!h.t.bindOem(oemData,size));
    CHECK(oemHashes == 2);
    CHECK(h.t.start(h.w,Peer,true));
    auto refuse = [&](const Bytes &q, unsigned code) {
        auto packet = h.send(Local,q);
        CHECK(num(packet.data) == 5 && num(packet.data,2) == code && !h.t.stats.started);
    };
    auto wrq = oemRRQ(); wrq[1] = 2;
    refuse(wrq,2);
    for (const char *path : {"/readwrite/mcfg.tmp","/readwrite/server_check.txt",
                             "/readonly/firmware/image/modem_oem/qdsp6m.qdb",
                             "/rfs//readonly/firmware/image/modem_oem/qdsp6_oemsw.mbn",
                             "/rfs/readonly/firmware/image/modem_oem/../modem_oem/qdsp6_oemsw.mbn",
                             "/rfs/readonly/firmware/image/modem_oem/QDSP6_OEMSW.MBN"}) {
        refuse(oemRRQ({},path),1);
        auto write = oemRRQ({},path); write[1] = 2;
        refuse(write,2);
    }
    refuse(oemRRQ({"blksize","336"}),8);
    refuse(oemRRQ({"blksize","8","rsize","524280"}),8);
    refuse(oemRRQ({"blksize","8","rsize","524281"}),8);
    refuse(oemRRQ({"seek",std::to_string(size)}),8);
    refuse(oemRRQ({"seek",std::to_string(size-1),"rsize","2"}),8);
    refuse(oemRRQ({"seek","4294967295","rsize","1"}),8);
    refuse(oemRRQ({"rsize","4294967296"}),8);
    refuse(oemRRQ({"tsize","0","TSIZE","0"}),8);
    auto stream = [&](unsigned block, unsigned offset, unsigned count, bool canonical) {
        const auto before = h.t.stats.acknowledged;
        const unsigned packets = count / block + 1;
        auto options = std::vector<std::string>{"blksize",std::to_string(block),"tsize","0",
                                                "seek",std::to_string(offset),"rsize",std::to_string(count)};
        const bool plain = block == 512 && !offset && count == size;
        Packet reply = h.send(Local,plain ? oemRRQ() : oemRRQ(options,Tftp::OemPath+(canonical?4:0)));
        const unsigned tid = reply.local;
        if (!plain) {
            options[3] = std::to_string(size);
            Bytes expected{0,6};
            for (const auto &s : options) {
                expected.insert(expected.end(),s.begin(),s.end());
                expected.push_back(0);
            }
            CHECK(reply.data == expected);
            reply = h.send(tid,ack(0));
        }
        unsigned off = 0;
        for (unsigned i = 1; i <= packets; ++i) {
            CHECK(reply.local == tid && num(reply.data) == 3 && num(reply.data,2) == i && i <= 65535);
            const unsigned left = count - off;
            const unsigned len = left > block ? block : left;
            CHECK(reply.data.size() == 4 + len);
            if (len) CHECK(!std::memcmp(reply.data.data()+4,oemData+offset+off,len));
            off += len;
            h.inject(tid,ack(i));
            if (i < packets && i % 2047 == 0) {
                h.w.sendError = EAGAIN; h.step();
                CHECK(h.w.tx.empty() && h.t.stats.acknowledged == before + off);
                h.inject(tid,ack(i+1)); h.step();
                CHECK(h.w.tx.empty() && h.t.stats.acknowledged == before + off);
                h.w.sendError = 0;
                blocked += 2;
            }
            h.step();
            if (i < packets) reply = h.one();
        }
        CHECK(h.w.tx.empty() && off == count && h.t.stats.acknowledged == before+count);
        ++roundTrips;
        verified += count;
        oemBlocks += packets;
    };
    stream(512,0,size,false);
    stream(337,0,size,true);
    stream(4000,0,size,true);
    stream(8,size-524279,524279,false); // final block 65535
    stream(8,size-524272,524272,true);  // zero terminator is block 65535
    stream(8,size-1,1,false);
    CHECK(oemHashes == 2 && h.t.stats.busy == blocked && blocked);
    CHECK(h.t.stats.complete == 6 && h.w.retired == 6);
    h.t.unbind();
    CHECK(h.t.bind(catalog,plrmcfg::kCount,hashFile) && h.t.start(h.w,Peer));
    CHECK(num(h.send(Local,oemRRQ()).data,2) == 1);
    h.t.unbind();
}
#ifdef PLR_TEST_PONG
#include "tftp-pong.hpp"
#endif
int main(int argc, char **argv) {
    const bool oem = argc == 2 && !std::strcmp(argv[1],"--oem");
    CHECK(oem || argc == 1 || (argc == 2 && !std::strcmp(argv[1],"--c11")));
    unbound();
    if (argc == 2) {
        for (unsigned i = 0; i < plrmcfg::kCount; ++i) {
            files[i].resize(plrmcfg::kFiles[i].bytes);
            CHECK(std::fread(files[i].data(),1,files[i].size(),stdin) == files[i].size());
            catalog[i] = {files[i].data(),files[i].size()};
        }
        if (oem) {
            oemData = static_cast<uint8_t *>(mmap(nullptr,Tftp::OemBytes,PROT_READ|PROT_WRITE,
                                                 MAP_PRIVATE|MAP_ANONYMOUS,-1,0));
            CHECK(oemData != MAP_FAILED);
            CHECK(std::fread(oemData,1,Tftp::OemBytes,stdin) == Tftp::OemBytes);
        }
        CHECK(std::fgetc(stdin) == EOF);
        if (oem) oemChecks();
        for (unsigned i = 0; i < plrmcfg::kCount; ++i) {
            const unsigned n = unsigned(files[i].size());
            roundTrip(i,512,0,n);
            roundTrip(i,7680,0,n);
            roundTrip(i,8,n-16,16);
            roundTrip(i,64,n-1,1);
        }
        roundTrip(4,8,0,unsigned(files[4].size()));
        retransmits();
        failures();
        concurrency();
        disconnect();
#ifdef PLR_TEST_PONG
        integration();
#endif
    }
    if (oem) CHECK(munmap(oemData,Tftp::OemBytes) == 0);
    std::printf("{\"assertions\":%u,\"round_trips\":%u,\"verified_bytes\":%u,\"state_bytes\":%zu,"
                "\"oem_data_frames\":%u,\"oem_busy\":%u,"
                "\"qrtr\":{\"grants\":%u,\"resumes\":%u,\"blocked\":%u,\"files\":%u,\"verified_bytes\":%u}}\n",
                checks,roundTrips,verified,sizeof(Tftp),oemBlocks,blocked,
                qrtrGrants,qrtrResumes,qrtrBlocked,qrtrFiles,qrtrBytes);
}
