// SPDX-License-Identifier: BSD-2-Clause-Patent
#if defined(KERNEL) || defined(NDEBUG)
#error Offline tests only
#endif
#include <cassert>
#include <cstdio>
#include <cstdarg>
#include <cstring>
#include <string>
#include "PlrAudioRoute.hpp"
#include "PlrAudioControl.hpp"
#include "PlrAdspTransport.hpp"
// The legacy monitor fixture has neither a published DMA grant nor a
// live producer. Use the same idle state objects as the generated worker.
namespace plraudio {
static adsp::Transport transport{};
static Playback playback{};
static Program program{};
}
using namespace plraudio;
extern "C" int writeMix(Ace6tAudioControl *, Ace6tAudioRing *, float *, unsigned);
namespace {
using IOReturn = int;
enum {kIOReturnSuccess, kIOReturnNotReady, kIOReturnExclusiveAccess};
struct IOUserClient {};
Ace6tAudioControl storage{}, *control = &storage;
Ace6tAudioRing output{}, *ring = &output;
Output plrOutput;
IOUserClient *outputOwner;
bool held, *controlLock = &held;
void IOLockLock(bool *lock) { assert(!*lock); *lock = true; }
void IOLockUnlock(bool *lock) { assert(*lock); *lock = false; }
uint64_t mach_absolute_time() { return 10; }
#include "service.inc"

void pcm() {
    IOUserClient a, b;
    uint8_t buf[kSlotBytes];
    Receipt t[3], other{};
    assert(request(&a,true) == kIOReturnNotReady);
    control->state = Ace6tAudioReady;
    assert(!request(&a,true) && !request(&a,true));
    assert(request(&b,true) == kIOReturnExclusiveAccess);
    assert(!request(&b,false) && outputOwner == &a);
    control->out_frames = kRing - 10;
    auto sample = [](unsigned i) {
        constexpr int16_t pattern[] = {-32768,-1,0,1,32767,1234,-30000};
        return pattern[i % 7];
    };
    for (unsigned i=0;i<3*kPeriod;++i)
        for (unsigned ch=0;ch<2;++ch)
            ring->samples[((kRing - 10 + i) % kRing)*2 + ch] = sample(i*2 + ch);
    assert(!plr_audio_stage_period(buf,sizeof(buf),0,&other));
    ring->produced = control->out_frames + kRing + 1;
    assert(!plr_audio_stage_period(buf,sizeof(buf),0,&other));
    ring->produced = control->out_frames + 3*kPeriod - 1;
    assert(!plr_audio_stage_period(nullptr,0,2,&other));
    ++ring->produced;
    assert(plr_audio_stage_period(nullptr,0,2,&other));
    assert(!plr_audio_complete_period(other));
    assert(!plr_audio_stage_period(buf,kPeriodBytes-1,0,&other));
    assert(!plr_audio_stage_period(buf,sizeof(buf),UINT32_MAX,&other));
    assert(!plr_audio_stage_period(buf,sizeof(buf),0,nullptr));
    for (unsigned p=0;p<3;++p) {
        memset(buf,0xa5,sizeof(buf));
        assert(plr_audio_stage_period(buf,sizeof(buf),p,&t[p]));
        assert(!plr_audio_stage_period(buf,sizeof(buf),p,&other));
        for (unsigned n=0;n<2*kPeriod;++n) {
            const uint16_t s = sample(2*kPeriod*p+n);
            assert(!buf[n*3] && buf[n*3+1]==(s&255) && buf[n*3+2]==(s>>8));
        }
        for (unsigned n=kPeriodBytes;n<sizeof(buf);++n) assert(buf[n]==0xa5);
    }
    assert(!plr_audio_complete_period(t[1]));
    assert(plr_audio_complete_period(t[0]));
    assert(!plr_audio_complete_period(t[0]));
    assert(plr_audio_complete_period(t[1]));
    assert(control->out_frames == kRing - 10 + 2*kPeriod);
    assert(!request(&a,false) && !plr_audio_complete_period(t[2]));
    assert(!request(&b,true) && !control->out_frames && !ring->produced);
    ring->produced = kPeriod;
    assert(plr_audio_stage_period(buf,sizeof(buf),0,&other));
    assert(!plr_audio_complete_period({t[0].epoch,0}));
    assert(plr_audio_complete_period(other));
    assert(control->out_frames==kPeriod);
    float samples[2*kPeriod];
    for (unsigned i=0;i<kPeriod;++i) { samples[2*i] = 0.5f; samples[2*i+1] = -0.5f; }
    assert(!writeMix(control,ring,samples,128) && !writeMix(control,ring,samples,352));
    assert(ring->mix_callbacks==2 && ring->produced==2*kPeriod);
    assert(plr_audio_stage_period(buf,sizeof(buf),0,&other));
    const uint8_t expected[] = {0,0xff,0x3f,0,1,0xc0};
    for (unsigned i=0;i<kPeriod;++i) assert(!memcmp(buf+6*i,expected,sizeof(expected)));
    assert(plr_audio_complete_period(other) && control->out_frames==2*kPeriod);
    puts("PASS pinned HAL WriteMix(128 + 352 frames) through the generated PCM service");
    ace6t_audio_retire();
    assert(!plr_audio_stage_period(buf,sizeof(buf),0,&other));
    assert(request(&b,true)==kIOReturnNotReady && !held);
    puts("PASS actual generated service, 3x480 stereo frames, S16 to Q23, ring wrap, close/restart, duplicate and stale replies");
}

void credits() {
    QcomGlink l{};
    auto &a = l.channel[0], &b = l.channel[1];
    a.up = a.used = b.up = b.used = 1;
    strcpy(a.name,"fastrpcglink-apps-dsp");
    strcpy(b.name,"adsp_apps");
    a.remote[0] = {1,39,1,0};
    a.remote[1] = {2,40,1,1};
    b.remote[0] = {1,512,1,0};
    b.remote[1] = {2,4096,0,0};
    route::Credits c{};
    c.sample(l);
    assert(c.online==3 && !c.rpc && c.gpr==512);
    a.remote[1].busy = 0;
    b.remote[1].valid = 1;
    c.sample(l);
    assert(c.online==3 && c.rpc==1 && c.gpr==4096);
    a.up = 0;
    c.sample(l);
    assert(c.online==2 && !c.rpc);
    l.broken=1;
    c.sample(l);
    assert(!c.online && !c.rpc && !c.gpr);
    route::Monitor m{5,0};
    assert(!m.due(0) && m.due(5) && !m.due(5) && m.due(55) && m.due(2005));
    assert(!m.due(2005) && m.due(30005) && m.done() && !m.due(UINT64_MAX));
    puts("PASS live credit accounting in RAM, delayed/reused/busy intents and link loss");
}

namespace worker {
const char kFirmwarePath[] = "/private/var/ngpu/fw/adsp/";
std::string directory;
bool released, plrGprLost, opened, finished;
unsigned now, reads, samples;
GprSpfProbe apm{};
QcomGlink link{};
uint64_t plrAudioNow() { return now; }
void startPendingWifi() { released = true; }
bool plr_motion_opened() { return opened; }
bool plr_motion_poll(bool active) { assert(active); return now<31000; }
void plr_motion_finish() { finished = true; }
void IOSleep(unsigned n) { assert(n==5); now+=n; }
struct Ace6tSmemBus {
    void pollGlink(QcomGlink &g) {
        assert(&g==&link);
        if(now>=250) g.channel[0].remote[0] = {1,40,1,0};
    }
};
struct FirmwareFile {
    FILE *handle = nullptr;
    uint64_t size = 0;
    int open(const char *path) {
        assert(released && !strncmp(path,kFirmwarePath,strlen(kFirmwarePath)));
        handle = fopen((directory+"/"+(path+strlen(kFirmwarePath))).c_str(),"rb");
        if (!handle) return ENOENT;
        assert(!fseek(handle,0,SEEK_END));
        size = static_cast<uint64_t>(ftell(handle));
        rewind(handle);
        return 0;
    }
    ~FirmwareFile() { if (handle) fclose(handle); }
};
int sheng_fw_read(FILE *file, unsigned off, void *b, unsigned n) {
    assert(!off && fread(b,1,n,file)==n); ++reads; return 0;
}
void IOLog(const char *format,...) {
    char line[256];
    va_list ap;
    va_start(ap,format);
    const int n = vsnprintf(line,sizeof(line),format,ap);
    va_end(ap);
    assert(n>0 && n<static_cast<int>(sizeof(line)));
    if (!strncmp(line,"PLR aroute ",11)) {
        assert(!strcmp(line,"PLR aroute v1 file=5 records=133 packets=17 max=3952 rc=0 ms=0 sent=0 play=0\n"));
        return;
    }
    assert(samples<7 && now==route::Monitor::schedule[samples++]);
    char expected[256];
    snprintf(expected,sizeof(expected),"PLR acredit v1 ms=%u online=3 tx40=%u gpr=512 need=3952 sent=0\n",
             now,now>=250?1u:0u);
    assert(!strcmp(line,expected));
}
#include "worker.inc"
void test(const char *dir) {
    Ace6tSmemBus bus;
    directory = dir;
    maintainMotion(bus);
    assert(!reads && !released && !samples);
    opened = true;
    apm.state = SpfReady;
    for (unsigned i=0;i<2;++i) {
        link.channel[i].used = link.channel[i].up = 1;
        strcpy(link.channel[i].name,i?"adsp_apps":"fastrpcglink-apps-dsp");
    }
    link.channel[1].remote[0] = {1,512,1,0};
    maintainMotion(bus);
    assert(reads==5 && samples==7 && finished && now==31000);
    puts("PASS generated worker, WPSS precedes all five file reads, actual route and seven credit records, tx40 0 to 1");
}
}
void routeTest(const std::string &dir) {
    route::Plan p{};
    auto read = [&](const route::File &f, uint8_t *dst) {
        FILE *file=fopen((dir+"/"+f.name).c_str(),"rb");
        assert(file && fread(dst,1,f.bytes,file)==f.bytes && fgetc(file)==EOF);
        assert(!fclose(file));
        return 0;
    };
    unsigned opens=0,configs=0,splits[3]{},count=0;
    auto inspect = [&](const uint8_t *packet, unsigned n) {
        GprPacket q{};
        assert(!gpr_decode(packet,n,&q) && n==q.size && n<=GPR_MAX_PACKET);
        assert(q.src_domain==GPR_DOMAIN_APPS && q.dst_domain==GPR_DOMAIN_ADSP);
        assert(q.src_port==(p.index<=2?route::kViPort:route::kSpeakerPort));
        assert(q.token==p.packets+1 && q.payload_bytes>=16);
        uint32_t h[4]; memcpy(h,q.payload,16);
        assert(!h[0]&&!h[1]&&!h[2]&&h[3]==q.payload_bytes-16);
        if (q.opcode==route::kOpen) { ++opens; assert(q.dst_port==1 && (n==648 || n==3112)); }
        else { ++configs; assert(q.opcode==route::kConfig); }
        if (p.index==4 && n>512) {
            assert(count<3); splits[count++]=h[3];
        }
        return true;
    };
    assert(!p.build(GPR_MAX_PACKET,read,inspect));
    assert(opens==2 && configs==15 && p.packets==17 && p.index==5);
    assert(count==2 && splits[0]==0xf48 && splits[1]==6904-0xf48 && p.largest==3952);
    printf("PASS pinned ACDB files=%u parameters=%u packets=%u largest=%u cal=%u+%u\n",
           p.index,p.records,p.packets,p.largest,splits[0],splits[1]);
    auto yes = [](const uint8_t*,unsigned){return true;};
    assert(!p.build(3112,read,yes) && p.packets>17 && p.largest==3112);
    assert(p.build(3111,read,yes)==EMSGSIZE && p.index==3);
    assert(p.build(4097,read,yes)==EINVAL);
    assert(p.build(4096,[](const auto &,uint8_t *){return ENOENT;},yes)==ENOENT && !p.packets);
    assert(p.build(4096,[&](const auto &f,uint8_t *b){read(f,b); b[34]^=1; return 0;},yes)==EILSEQ && !p.packets);
    assert(p.build(4096,read,[](const uint8_t*,unsigned){return false;})==EPROTO && !p.packets);
    uint32_t bad[]={1,1,UINT32_MAX,0,0,0};
    assert(!route::Plan::record(reinterpret_cast<uint8_t *>(bad),sizeof(bad)));
    bad[2]=4;
    assert(!route::Plan::record(reinterpret_cast<uint8_t *>(bad),20));
    bad[3]=1;
    assert(!route::Plan::record(reinterpret_cast<uint8_t *>(bad),24));
    puts("PASS atomic OPEN bounds, SET_CFG split, bad/truncated parameters and missing or corrupted calibration");
}
}
int main(int argc,char **argv) {
    assert(argc==2);
    pcm(); credits(); routeTest(argv[1]); worker::test(argv[1]);
}
