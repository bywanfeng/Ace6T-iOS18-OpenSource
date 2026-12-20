#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""R64 host-only ADSP-to-HAL integration. Run from the isolated project root.
No driver is changed. Synthetic board capabilities exist only in the RAM fixture.
"""
import hashlib
import os
from pathlib import Path
import subprocess as sp
import sys
import tempfile

if not __debug__:
    sys.exit("assertions required")
root = Path.cwd().resolve()
tests = root/'tools/tests/r64'
device = root/'port-full74/device'
board = root/'work/board/pinned/UniXNU-ace6t-ios27/board/package'
fw = root/'work/plr110-fw-cache'
sys.dont_write_bytecode = True
sys.path.insert(0,str(device/'scripts'))
from plr_acdb import files


def between(src,start,end):
    i = src.index(start)
    return src[i:src.index(end,i)]


def harness():
    dsp = (tests/'test-dsp.cpp').read_text()
    play = (tests/'test-play.cpp').read_text()
    # Keep both test contracts, but remove their separate simulated transports.
    # The only AP receive path is Transport::receive registered by Transport::bind.
    source = play[:play.index('static void read(')]
    source += dsp[:dsp.index('void tick()')]
    source += r"""
QcomGlink remote{};
QcomGlinkChannel *peerRpc,*peerGpr;
std::vector<Bytes> packets;
std::vector<Wire> calls;
static uint8_t profile[608];
static constexpr uint64_t epoch=12;

void collect(void *,QcomGlinkChannel *c,const uint8_t *data,unsigned n) {
    if (c==peerRpc) {
        assert(n==sizeof(Wire));
        Wire w{};
        memcpy(&w,data,sizeof(w));
        calls.push_back(w);
    } else {
        assert(c==peerGpr);
        packets.emplace_back(data,data+n);
    }
}
void exchange() {
    // Bounded, serial, no recursive callbacks. Both sides own real RAM FIFOs.
    for (unsigned i=0;i<8;++i) {
        assert(qcom_glink_poll(&remote)>=0);
        assert(qcom_glink_poll(&link)>=0);
    }
    assert(!remote.broken && !link.broken && !remote.dropped && !link.dropped);
}
void tick() {
    d.tick(link,intent,jobs,playback,lease,now,false);
    exchange();
}
void inject(QcomGlinkChannel *c,const void *buf,unsigned n,bool=true) {
    assert(c==rpc || c==gpr);
    unsigned before=link.rx_data;
    assert(qcom_glink_send(&remote,c==rpc?peerRpc:peerGpr,buf,n)==QcomGlinkOk);
    exchange();
    assert(link.rx_data==before+1);
}
"""
    source += between(dsp,'void response(','    qcom_glink_init(&link')
    source += r"""
    assert(!control->state && !outputOwner && !held);
    packets.clear(); calls.clear(); publications=0;
    qcom_glink_init(&link,{&th,&tt,tx,sizeof(tx)},{&rh,&rt,rx,sizeof(rx)},[](void*){},nullptr);
    qcom_glink_init(&remote,{&rh,&rt,rx,sizeof(rx)},{&th,&tt,tx,sizeof(tx)},[](void*){},nullptr);
    QcomGlinkClient receive{nullptr,collect},passive{};
    static uint8_t inRpc[4*128],outRpc[4*40],inGpr[4*512],outGpr[4*4096];
    const char *a="fastrpcglink-apps-dsp", *b="adsp_apps";
    rpc=qcom_glink_channel(&link,a,128,4,inRpc,&passive,nullptr,0);
    gpr=qcom_glink_channel(&link,b,512,4,inGpr,&passive,nullptr,0);
    // Invert peer channel order to catch code that confuses remote/local IDs.
    peerGpr=qcom_glink_channel(&remote,b,4096,4,outGpr,&receive,nullptr,1);
    peerRpc=qcom_glink_channel(&remote,a,40,4,outRpc,&receive,nullptr,1);
    exchange();
    for (auto *c:{rpc,gpr,peerRpc,peerGpr}) assert(c && c->up && c->lcid!=c->rcid);
    assert(playback.install(profile,sizeof(profile)));
"""
    source += between(dsp,'    assert(d.prepare(link,timeMs,library));','    assert(th==8 && word(tx+4)')
    source += r"""
    assert(intent.phase==Intent::Available && !intent.sent && packets.empty() && calls.empty());
}
"""
    source += between(dsp,'void checkRpc(','\n}\nint main(')
    source += '\n'+between(play,'constexpr uint32_t handle=', 'struct Rig {')
    source += r"""
struct Rig {
    Playback &play=playback;
    Program &p=jobs;
    uint64_t &now=::now;
"""
    source += between(play,'    alignas(4096) uint8_t pcm','    std::vector<Bytes> packets;').replace('uint64_t now=100;', '')
    source += between(play,'    static Rig &self(', '    static void collect(')
    source += r"""
    explicit Rig(bool haveRpc=true) {
        setup(haveRpc);
"""
    source += between(play,'        auto &b=owner;', '    ~Rig()')
    source += r"""
    ~Rig() {
        d.reset();
        domain::owner=nullptr;
        assert(!outputOwner && !control->state && !held);
    }
    void step() { ++now; tick(); }
    void boot(bool bind=true) {
        assert(!memcmp(&owner.lease,&lease,sizeof(lease)));
        if (bind) assert(play.bind(epoch,owner,PlaybackHal::kernel()));
        connect();
        assert(d.channel==rpc && d.gpr==gpr && d.play==&play && d.program==&p);
        assert(rpc->context==&d && gpr->context==&d);
        assert(rpc->client.receive==Transport::receive && gpr->client.receive==Transport::receive);
        assert(packets.size()==1 && !publications && !on);
        managerReply(true);
        assert(d.amdb.ignored==1 && packets.size()==1);
        managerReply(); fd(0); managerReply(); managerReply(); fd(1); managerReply();
        assert(d.amdb.pending && d.amdb.step==Manager::UnloadRx);
        assert(packets.size()==5 && !publications && !on && p.phase==Program::Staged);
        // A final AMDB acknowledgement is the only event that unlocks the map.
        managerReply();
        assert(d.state==Transport::Online && d.amdb.sent==5);
        assert(packets.size()==(bind?6:5) && !publications && !on);
        // Handle real listener messages while a GPR request is pending.
        stream();
        assert(d.rpc.sent==17 && d.rpc.reverse==8 && ::calls.size()==17);
        assert(d.rpc.fdOpened==3 && d.rpc.fdClosed==3 && d.state==Transport::Online);
        assert(packets.size()==(bind?6:5));
    }
"""
    source += between(play,'    GprPacket parsed(', '    bool reply(')
    source += '    void reply(unsigned index,unsigned error=0,unsigned corrupt=0) {\n'
    source += between(play,'        GprPacket q=parsed(index),r{};', '        assert(n && !play.receive(')
    source += r"""
        assert(n);
        inject(gpr,wire,n);
    }
    void start() {
        boot();
        for (unsigned i=5;i<28;++i) {
            assert(d.state==Transport::Online && packets.size()==i+1 && !publications && !on);
            if (i==5) assert(parsed(i).opcode==Playback::kMap);
            if (i==6) assert(parsed(i).opcode==Playback::kOn);
            reply(i,0,5); step();
            reply(i,0,6); step();
            assert(packets.size()==i+1 && !publications && !on);
            reply(i);
            reply(i); // duplicate cannot advance the graph
            assert(packets.size()==i+1 && !publications);
            if (i==27) assert(p.viRunning && play.phase==Playback::Monitor);
            step();
        }
        assert(p.index==21 && p.phase==Program::Running && play.phase==Playback::Live);
        assert(packets.size()==28 && publications==1 && !on && !control->out_frames);
    }
"""
    source += between(play,'    void produce(', '\nvoid normal()')
    source += r"""
void positive() {
    Rig r;
    r.start();
    r.produce(2);r.step();
    assert(!r.cleans && !r.on && packets.size()==28);
    r.produce(1);r.step();
    assert(r.cleans==3 && r.on==3 && packets.size()==31 && !control->out_frames);
    const uint8_t pair[]={0,0xff,0x3f,0,1,0xc0};
    for(unsigned j=0;j<3;++j) {
        const auto q=r.parsed(28+j);
        assert(q.opcode==Playback::kWrite && word(q.payload)==4096*j);
        for (unsigned n=0;n<480;++n) assert(!memcmp(r.pcm+4096*j+6*n,pair,sizeof(pair)));
    }
    r.reply(28,0,7); r.reply(30); r.reply(30); r.step();
    assert(!control->out_frames && !playback.completed);
    r.reply(28); r.step(); assert(control->out_frames==480 && playback.completed==1);
    r.reply(29); r.step(); assert(control->out_frames==1440 && playback.completed==3);
    assert(playback.drain(epoch) && r.off==3 && !control->state);
    unsigned index=31;
    for(auto op:{Playback::kStop,Playback::kClose,Playback::kStop,Playback::kClose,Playback::kUnmap,Playback::kOff}) {
        r.step(); assert(packets.size()==index+1 && r.parsed(index).opcode==op);
        r.reply(index++);
    }
    r.step();
    assert(!r.trips && !jobs.viRunning && playback.phase==Playback::Closed);
    assert(d.state==Transport::Online && remote.rx_data==54 && link.rx_data>54);
    printf("PASS single d.tick, GLINK handshake + peer RX=%u AP RX=%u, 17 FastRPC / 8 reverse / 5 AMDB / 23 MAP+PRM+graph / 3 PCM / 6 close; HAL 0 -> 480 -> 1440 frames\n",
           remote.rx_data,link.rx_data);
}
void negatives() {
    {
        Rig r(false);
        r.step();
        assert(d.state==Transport::NoOwner && packets.empty() && calls.empty() && !publications);
    }
    {
        Rig r;
        r.boot(false);
        r.step(); assert(d.state==Transport::Online && packets.size()==5 && !publications && !r.on);
    }
    for (unsigned kind=0;kind<3;++kind) {
        Rig r;
        // All receipts are internally consistent, but are not the same
        // allocation. Even one differing field must stop the transaction.
        if (kind==0) proof.grant.key=++lease.key;
        if (kind==1) lease.pool+=4096; // unchanged aligned start
        if (kind==2) ++lease.rawCount,++lease.finalCount;
        lease.crc=plrAudioCrc(&lease);
        assert(domain::valid(lease) && r.owner.valid(lease.epoch));
        const auto initial=control->out_frames;
        assert(r.play.bind(lease.epoch,r.owner,PlaybackHal::kernel()));
        r.step();
        assert(d.state==Transport::Lost && packets.empty() && calls.empty() && !r.on);
        assert(control->out_frames==initial && !publications && playback.phase==Playback::Failed);
    }
    for (unsigned mode=0;mode<10;++mode) {
        Rig r;
        r.start();
        r.produce(3);r.step();
        assert(packets.size()==31 && !control->out_frames && r.on==3);
        if (mode==7) { ++lease.key; lease.crc=plrAudioCrc(&lease); }
        if (mode==8) { lease.pool+=4096; lease.crc=plrAudioCrc(&lease); }
        if (mode==9) { ++d.rpc.grant.key; r.reply(28); }
        if (mode==0) current=false;                   // RPC lease revoked
        if (mode==1) r.authorized=false;              // PCM owner revoked
        if (mode==2) r.vi=false;                      // VI monitor inactive
        if (mode==3) r.reply(28,0,2);                 // wrong returned handle
        if (mode==4) now+=81;                         // stuck buffer
        if (mode==5) { assert(!request(&user,false) && !request(&user,true)); r.reply(28); }
        if (mode==6) { current=false; r.reply(28); }   // revoked before callback
        r.step();
        assert(d.state==Transport::Lost && jobs.phase==Program::Failed && playback.phase==Playback::Failed);
        assert(!control->state && !control->out_frames && !playback.completed);
        assert(!rpc->context && !gpr->context && r.trips==1 && r.off==3);
        r.reply(29); r.step();
        assert(r.trips==1 && !control->out_frames && packets.size()==31);
    }
    puts("PASS full lease equality at start, active change and callback, absent RPC/PCM, dual revocation, VI loss, wrong handle, timeout, HAL restart, late callback isolation");
}
}

int main(int argc,char **argv) {
    assert(argc==3);
    cache=argv[1];
    assert(!readFile(argv[2],profile,sizeof(profile)));
    positive();
    negatives();
}
"""
    assert source.count('d.tick(')==1
    for forbidden in ('play.progress(', 'play.receive(', 'playback.receive(', 'playback.progress('):
        assert forbidden not in source
    return source


def main():
    for suffix, sha in (
            ('tx','081d21f6e322df95094d265a1b3267fd7631ae67c80b79448f2a81b79039398c'),
            ('rx','32fd5ab0135b1e4f537d532dd4771219859506a7e8c031d387aec0217cc6ec45')):
        assert hashlib.sha256((fw/'adsp'/f'libtfadsp_sb5_5_{suffix}.so').read_bytes()).hexdigest()==sha
    assert len(files(fw/'tfa'))==5
    with tempfile.TemporaryDirectory(prefix='dsp-play-') as folder:
        t = Path(folder).resolve()
        stage = t/'stage'
        env = dict(os.environ,PLR_PROJECT_ROOT=str(root),TMPDIR=str(t),CLANG_MODULE_CACHE_PATH=str(t/'modules'))
        def run(*cmd):
            sp.run(cmd,cwd=t,env=env,check=True,timeout=90)
        sp.run([sys.executable,'-B',device/'scripts/plr_peripherals.py','--stage-only',stage,'--ace',board],
               cwd=t,env=env,check=True,timeout=90,stdout=sp.DEVNULL)
        for h in ('PlrAdspTransport.hpp','PlrPlayback.hpp','PlrAudioControl.hpp','PlrAdspRpc.hpp'):
            assert (stage/h).read_bytes()==(device/'package'/h).read_bytes()
        run(sys.executable,'-B',board.parent/'scripts/export-ace6t-tfa-profile.py',
            fw/'tfa/tfa98xx.cnt',t/'profile.bin','--binary')
        hal=(board.parent/'hal/Ace6tAudioPlugIn.c').read_text()
        (t/'mix.inc').write_text(between(hal,'static inline int16_t toS16(','static OSStatus EndIOOperation('))
        service=(stage/'Ace6tAudioService.cpp').read_text()
        begin=service.index('IOReturn request(')
        (t/'service.inc').write_text(service[begin:service.index('\n}\n}',begin)+2]+'\n'+
                                     service[service.index('extern "C" bool plr_audio_stage_period'):])
        flags=['-O1','-g','-Wall','-Wextra','-Werror','-fsanitize=address,undefined','-fno-sanitize-recover=all',
               '-I',stage,'-I',board,'-I',t,'-I',tests]
        objects=[]
        for source in (board/'Adsp/ShengGpr.c',stage/'QcomGlink.c',tests.parent/'r62/test-audio-hal.c'):
            obj=t/(source.stem+'.o')
            run('xcrun','clang','-std=c11',*flags,'-c',source,'-o',obj)
            objects.append(obj)
        unit=t/'cross.cpp'
        unit.write_text(harness())
        run('xcrun','clang++','-std=c++17',*flags,'-fno-exceptions','-fno-rtti',unit,*objects,'-o',t/'test')
        run(t/'test',fw,t/'profile.bin')


if __name__=='__main__':
    main()
