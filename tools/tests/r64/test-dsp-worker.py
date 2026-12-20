#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""R64 two-channel worker, real module reads, no hardware owner. Based on R63 test-audio-worker."""
import os
import sys
import tempfile
from pathlib import Path
import subprocess as sp

if not __debug__:
    raise SystemExit('requires assertions')

here=Path(__file__).resolve().parent
root=here.parents[2]
a=root/'work/board/pinned/UniXNU-ace6t-ios27/board/package'
cache=root/'work/plr110-fw-cache/tfa'
h=(here.parent/'r63/test-audio.cpp').read_text()
prefix=h[:h.index('static void consumer(')]
base=(here.parent/'r62/test-audio.cpp').read_text()
files=base[base.index('struct FirmwareFile {'):base.index('void IOLog(const char *format,...)')]
files=files.replace('handle = fopen((directory+"/"+(path+strlen(kFirmwarePath))).c_str(),"rb");',
                  'handle = fopen(strstr(path,"tfa-speaker")?profile:(directory+(strstr(path,"libtfadsp")?"/../adsp/":"/")+(path+strlen(kFirmwarePath))).c_str(),"rb");')
# Generate a fresh stage with the regular board generator. Compile only
# the entry gating audio setup, the real worker, and its RAM transport.
with tempfile.TemporaryDirectory(prefix='plr-audio-worker-') as tmp:
    d=Path(tmp)
    stage=d/'stage'
    os.environ.update(PLR_PROJECT_ROOT=str(root),TMPDIR=tmp,CLANG_MODULE_CACHE_PATH=str(d/'cache'))
    sp.run([sys.executable,'-B',root/'port-full74/device/scripts/plr_peripherals.py',
            '--stage-only',stage,'--ace',a],stdout=sp.DEVNULL,check=True)
    sp.run([sys.executable,'-B',a.parent/'scripts/export-ace6t-tfa-profile.py',
            cache/'tfa98xx.cnt',d/'profile.bin','--binary'],check=True)
    worker=(stage/'Ace6tAdsp.cpp').read_text()
    methods=worker[worker.index('plraudio::route::Plan plrRoute;'):worker.index('int runAdsp() {')]
    arm=worker[worker.index('    const auto plrArmAudio='):worker.index('    Ace6tSmemBus bus;',worker.index('    const auto plrArmAudio='))]
    entry=worker[worker.index('                if (!sensorsOnly && amplifierProbe == 6'):worker.index('                plrRouteHooks = {};')]
    prefix=prefix.replace('assert(!strncmp(fmt,"PLR areserve ",13) || !strncmp(fmt,"PLR aintent ",12));','assert(!strncmp(fmt,"PLR a",5));')
    code=prefix+r"""
    const char kFirmwarePath[]="/private/var/ngpu/fw/adsp/";
    const char *profile;
    std::string directory;
    bool released,plrGprLost;
    unsigned now,reads;
    GprSpfProbe apm{};
    QcomGlink link{};
    uint64_t plrAudioNow(){return now;}
    void startPendingWifi(){released=true;}
    bool plr_motion_opened(){return true;}
    bool plr_motion_poll(bool b){assert(b);return now<31'000;}
    void plr_motion_finish(){assert(now==31000);}
    void IOSleep(unsigned n){assert(n==5);now+=n;}
    struct Ace6tSmemBus {
        void pollGlink(QcomGlink &g) {
            if (now==250 && g.tx_messages) {
                uint32_t ack[]={8|(5u<<16),1,5|(5u<<16),1,40,9};
                memcpy((void*)g.rx.data,ack,sizeof(ack)); *g.rx.head=sizeof(ack);
                assert(qcom_glink_poll(&g)==2);
            }
        }
    };
    """+files+methods+r"""
    int main(int argc,char **argv){
        assert(argc==4);
        unsigned mode=std::stoi(argv[3]);
        directory=argv[1];profile=argv[2];
        uint64_t starts[40],sizes[40];
        for (unsigned i=0;i<40;++i) {starts[i]=0x100000000ULL+0x100000*i; sizes[i]=0x100000;}
        lease={PLR_AUDIO_TAG,12,34,0xbc000000,0xbd001000,PlrAudioPdBytes,PlrAudioPoolBytes,3,3,31,0};
        lease.crc=plrAudioCrc(&lease);
        heapPair[0]=lease.heap;heapPair[1]=lease.heapBytes;
        if(mode==1) ++lease.key;
        plr_audio_boot(12,34,0x200000000ULL,0x100000,0x84000000,0x85000000,starts,sizes,40);
        uint32_t rh=0,rt=0,th=0,tt=0;
        uint8_t rx[256]{},tx[256]{};
        unsigned kicks=0;
        qcom_glink_init(&link,{&th,&tt,tx,256},{&rh,&rt,rx,256},[](void *p){++*static_cast<unsigned*>(p);},&kicks);
        link.version_sent=link.version_agreed=1;
        QcomGlinkClient cb{};
        auto *c=qcom_glink_channel(&link,"fastrpcglink-apps-dsp",0,0,nullptr,&cb,nullptr,0);
        assert(c);
        c->open_sent=c->open_acked=c->remote_open=c->up=1;
        c->rcid=5;
        auto *r=qcom_glink_channel(&link,"adsp_apps",0,0,nullptr,&cb,nullptr,0);
        assert(r);
        r->open_sent=r->open_acked=r->remote_open=r->up=1;
        r->rcid=6; r->remote[0]={1,4096,1,0};
        unsigned amplifierProbe=6;
        bool sensorsOnly=mode==2;
        int status=ENOTSUP;
        Ace6tSmemBus bus;
        apm.state=SpfReady;
    """ +arm+entry+r"""
        assert((mode==0 ? 8 : 0)==th);
        assert(released && reads==(!mode?8u:mode==2?5u:6u));
        assert(plrRoute.index==5 && plrRoute.packets==17);
        if (!mode)assert(intent.phase==Intent::Available && program.phase==Program::Staged && program.count==21);
        assert(!transport.rpc.sent && !transport.amdb.sent && !playback.completed);
        if (!mode) assert(transport.state==adsp::Transport::NoOwner && transport.libraries.valid==2);
        else assert(transport.state==adsp::Transport::Off);
        printf("worker mode=%u read=%u plan=%u tx=%u commands=%u buffered=%d\n",mode,reads,plrRoute.packets,th,program.count,intent.phase==Intent::Available);
    }
    """
    (d/'worker.cpp').write_text(code)
    (d/'mach').mkdir(exist_ok=True)
    (d/'mach/vm_param.h').write_text('typedef int boolean_t; typedef unsigned ppnum_t;\n#define PAGE_SHIFT 14\n')
    flags=['-O1','-Wall','-Wextra','-Werror','-fsanitize=address,undefined','-fno-sanitize-recover=all','-I',stage,'-I',a,'-I',d]
    for src,obj in [(stage/'QcomGlink.c','glink.o'),(a/'Adsp/ShengGpr.c','gpr.o')]:
        sp.run(['xcrun','clang','-std=c11',*flags,'-c',src,'-o',d/obj],check=True)
    sp.run(['xcrun','clang++','-std=c++17',*flags,d/'worker.cpp',d/'glink.o',d/'gpr.o','-o',d/'worker'],check=True)
    (d/'badprofile.bin').write_bytes(bytes(608))
    for mode in range(4):sp.run([d/'worker',cache,d/('profile.bin' if mode!=3 else 'badprofile.bin'),str(mode)],check=True)
