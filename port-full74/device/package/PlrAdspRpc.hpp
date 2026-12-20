// SPDX-License-Identifier: BSD-2-Clause-Patent
// PLR110 FastRPC wire and apps_std protocol adapted from Ace6tAudioFastRpc.h
// (zhangxucheng018/UniXNU-ace6t-ios27 a92ee1d81f45e6dbebe28abe8bc8429e75587d9c).
// One event loop, no nested GLINK polls. No DMA setup, page donation, file
// writes, or arbitrary path access. A live owner must supply a revocable map.
#pragma once
#include "PlrAudioControl.hpp"
#include "PlrAdspGrant.hpp"

namespace plraudio {
namespace adsp {
constexpr unsigned page=4096, dataBytes=0xc3000, replyOffset=0x83000;
constexpr unsigned replyBytes=dataBytes-replyOffset, listenerBytes=0x42000;
constexpr unsigned bodyBytes=2048, pid=2000002, apps=0x100;
static_assert(dataBytes+3*page==PlrAudioRpcBytes && page+listenerBytes==0x43000);
struct Module {
    const char *name;
    unsigned length, offset, capacity, crc, id;
};
constexpr Module modules[]={
    {"libtfadsp_sb5_5_tx.so",13484,0x44000,0x4000,0x9980c39f,0x1700b912},
    {"libtfadsp_sb5_5_rx.so",240612,0x48000,0x3b000,0xfd8bee58,0x1700b911}
};
static_assert(modules[0].offset+modules[0].capacity==modules[1].offset &&
              modules[1].offset+modules[1].capacity==replyOffset);
struct Libraries {
    // Private AP copy. No reads from a DSP-mutable image when servicing a request.
    uint8_t files[replyOffset-0x44000];
    unsigned valid;
    const uint8_t *data(unsigned i) const { return files+(modules[i].offset-0x44000); }
    template<typename Read> bool prepare(Read read) {
        valid=0;
        for (const auto &m:modules) {
            auto *p=files+(m.offset-0x44000);
            if (read(m.name,p,m.length) || route::crc(p,m.length)!=m.crc ||
                __builtin_memcmp(p,"\177ELF\1\1\1",7) || p[16]!=3 || p[17] || p[18]!=164 || p[19])
                return false;
            ++valid;
        }
        return true;
    }
};

inline bool validGrant(const RpcGrant &g, const PlrAudioLease &r) {
    // compute-cb@2 reg=4, dsp-iova-format=1. No fixed IOVA or CB index.
    return r.epoch && r.key && r.tag==PLR_AUDIO_TAG && r.flags==PlrAudioAll &&
           r.crc==plrAudioCrc(&r) && plrAudioLayout(&r) &&
           r.rawCount && r.rawCount==r.finalCount && r.rawCount<=2048 &&
           g.epoch==r.epoch && g.key==r.key && g.heap==r.heap &&
           g.physical==plrAudioRpcBase(&r) && g.base && !(uintptr_t(g.base)&4095) &&
           uintptr_t(g.base)<=UINTPTR_MAX-dataBytes && g.bytes==dataBytes &&
           (g.iova>>32)==(4u<<24) && uint32_t(g.iova) && !(g.iova&4095) &&
           uint32_t(g.iova)<=0x100000000ULL-dataBytes &&
           g.clean && g.invalidate && g.current && g.current(g);
}
struct Wire {
    uint32_t process, thread;
    uint64_t ctx;
    uint32_t handle, scalar;
    uint64_t address, bytes;
};
struct Pair { uint64_t address,length; };
struct Map { uint32_t process,fd,offset,flags; uint64_t address; uint32_t num,length; };
struct Unmap { uint32_t process,fd; uint64_t address,length; };
static_assert(sizeof(Wire)==40 && sizeof(Pair)==16 && sizeof(Map)==32 && sizeof(Unmap)==24);
constexpr uint32_t scalar(unsigned method,unsigned in,unsigned out) {
    return (method<<24)|(in<<16)|(out<<8);
}
inline uint32_t word(const uint8_t *p) { uint32_t w; __builtin_memcpy(&w,p,4); return w; }
inline unsigned alignUp(unsigned n,unsigned a) { return (n+a-1)&~(a-1); }
struct Span {
    const uint8_t *p;
    unsigned size;
    bool text(const char *s) const {
        return p && size==__builtin_strlen(s)+1 && !__builtin_memcmp(p,s,size);
    }
};
struct Call {
    enum State:unsigned { Free,Pending,Sent,Done };
    State state;
    Wire wire;
    uint64_t limit;
    unsigned used,status;
    unsigned offset[4],size[4];
    bool output(const uint8_t *base,unsigned i,void *out,unsigned n) const {
        if (i>=4 || !offset[i] || !n || n!=size[i] || offset[i]>used || n>used-offset[i]) return false;
        Pair descriptor{};
        __builtin_memcpy(&descriptor,base+16*i,16);
        if (descriptor.address!=uintptr_t(base+offset[i]) || descriptor.length!=n) return false;
        __builtin_memcpy(out,base+offset[i],n);
        return true;
    }
};

struct Rpc {
    enum Phase:unsigned { Idle,Attach,Listen,Open,Register,Waiting,Mapping,Unmapping,Failed };
    Phase phase;
    RpcGrant grant;
    const Libraries *libs;
    Call call;
    uint64_t mapped[2],seq;
    unsigned sent,ignored,early,reverse,streams,pos[2],selected,replySize,ctx,fdOpened,fdClosed;
    unsigned failure;
    uint8_t body[bodyBytes];
    bool fault(unsigned error) { failure=error; phase=Failed; return false; }
    bool live() const {
        return phase!=Idle && phase!=Failed && grant.current && grant.current(grant);
    }
    bool begin(Phase step,uint64_t now,uint32_t process,uint32_t handle,unsigned method,
               unsigned in,unsigned out,const Span *args=nullptr) {
        if (!live() || call.state!=Call::Free || in>4 || out>4-in || ((in+out) && !args) ||
            seq>=UINT64_MAX>>16 || now>UINT64_MAX-2500) return fault(EINVAL);
        const bool listener=step==Waiting;
        const unsigned count=in+out, slot=listener?page:0, capacity=listener?listenerBytes:page;
        uint8_t *mem=grant.base+slot;
        const uint64_t address=grant.iova+slot;
        // The metadata tail is fd list, CRCs, poll word and DSP counters.
        unsigned used=40*count+16*8+64*4+4+12*8;
        call={};
        __builtin_memset(mem,0,page);
        for (unsigned i=0;i<count;++i) {
            unsigned n=args[i].size;
            uint32_t list[]={unsigned(n!=0),i};
            __builtin_memcpy(mem+count*16+8*i,list,8);
            if (!n) continue;
            unsigned start=alignUp(used,128);
            if (start>capacity || n>capacity-start || (i<in && !args[i].p)) return fault(EMSGSIZE);
            const Pair buffer{uintptr_t(mem+start),n};
            const unsigned first=start&~4095u;
            const Pair pages{address+first,alignUp(start-first+n,page)};
            __builtin_memcpy(mem+16*i,&buffer,16);
            __builtin_memcpy(mem+count*24+16*i,&pages,16);
            __builtin_memset(mem+used,0,start-used);
            if (i<in) __builtin_memcpy(mem+start,args[i].p,n);
            else __builtin_memset(mem+start,0,n);
            call.offset[i]=start; call.size[i]=n;
            used=start+n;
        }
        grant.clean(mem,used);
        // Bits 0..3 select the audio PD (message index 1), 6..15 select the
        // outstanding slot, 16..63 are a non-reusable serial, even across SSR.
        call.wire={process,1,(++seq<<16)|(listener?129u:65u),handle,scalar(method,in,out),address,page};
        call.used=used; call.limit=now+2000; call.state=Call::Pending;
        phase=step;
        return true;
    }
    bool attach(const RpcGrant &g,const PlrAudioLease &r,const Libraries &library,uint64_t now) {
        if (phase!=Idle || library.valid!=2 || !validGrant(g,r)) return fault(EINVAL);
        grant=g; libs=&library; phase=Attach;
        constexpr char name[]="audiopd";
        const uint32_t info[]={pid,sizeof(name),1};
        const Pair heap{g.heap,PlrAudioPdBytes};
        const Span args[]={{(const uint8_t*)info,sizeof(info)},{(const uint8_t*)name,sizeof(name)},
                           {(const uint8_t*)&heap,sizeof(heap)}};
        return begin(Attach,now,0,1,8,3,0,args);
    }
    bool next(uint64_t now,unsigned status) {
        const uint32_t prev[]={ctx,status,status?0:replySize,bodyBytes};
        const Span args[]={{(const uint8_t*)prev,sizeof(prev)},{grant.base+replyOffset,prev[2]},
                           {nullptr,16},{nullptr,bodyBytes}};
        return begin(Waiting,now,pid,7,6,2,2,args);
    }
    bool append(const void *data,unsigned n,unsigned capacity) {
        if (n>capacity || replySize>replyBytes-4 || (n && !data)) return false;
        unsigned start=capacity?alignUp(replySize+4,8):replySize+4;
        if (start>replyBytes || capacity>replyBytes-start) return false;
        auto *p=grant.base+replyOffset;
        __builtin_memcpy(p+replySize,&capacity,4);
        __builtin_memset(p+replySize+4,0,start-replySize-4+capacity);
        if (n) __builtin_memcpy(p+start,data,n);
        replySize=start+capacity;
        return true;
    }
    static int module(const Span &path,const Span &mode) {
        if (!path.p || !path.size || path.p[path.size-1] ||
            (!mode.text("r") && !mode.text("rb"))) return -1;
        unsigned at=0;
        for (unsigned n=0;n+1<path.size;++n) {
            if (!path.p[n] || path.p[n]=='\\') return -1;
            if (path.p[n]=='/') {
                if (n-at==2 && path.p[at]=='.' && path.p[at+1]=='.') return -1;
                at=n+1;
            }
        }
        Span leaf{path.p+at,path.size-at};
        return leaf.text(modules[0].name)?0:leaf.text(modules[1].name)?1:-1;
    }
    static bool unpack(Span payload,Span *args,unsigned in,unsigned out) {
        unsigned at=0;
        for (unsigned i=0;i<in+out;++i) {
            if (at>payload.size || payload.size-at<4) return false;
            unsigned n=word(payload.p+at); at+=4;
            args[i]={nullptr,n};
            if (i>=in || !n) continue;
            at=alignUp(at,8);
            if (at>payload.size || n>payload.size-at) return false;
            args[i].p=payload.p+at; at+=n;
        }
        return at==payload.size;
    }
    bool dispatch(uint64_t now,unsigned handle,unsigned sc,unsigned length) {
        constexpr unsigned bad=14, unsupported=20;
        replySize=0;
        Span a[6]{};
        const unsigned in=(sc>>16)&255, out=(sc>>8)&255;
        if (length>bodyBytes || in+out>6 || (sc&255) || !unpack({body,length},a,in,out))
            return next(now,bad);
        if (!handle && sc==scalar(0,2,2)) {
            if (!a[1].text("apps_std")) return next(now,0x3e);
            const unsigned result[]={apps,0};
            return next(now,a[2].size==8 && append(result,8,8) && append(nullptr,0,a[3].size)?0:bad);
        }
        if (handle!=apps) return next(now,unsupported);
        if (sc==scalar(31,5,1) && a[0].size==20 && word(a[0].p)==36 && a[5].size==8) {
            const int idx=module(a[3],a[4]);
            if (idx<0) return next(now,ENOENT);
            selected=unsigned(idx);
            if (mapped[selected] || (streams&(1u<<selected))) return next(now,EBUSY);
            const auto &m=modules[selected];
            auto *dst=grant.base+m.offset;
            __builtin_memcpy(dst,libs->data(selected),m.length);
            __builtin_memset(dst+m.length,0,m.capacity-m.length);
            grant.clean(dst,m.capacity);
            const Map map{pid,14+selected,0,2,uintptr_t(dst),16,0};
            const Pair pageList{grant.iova+m.offset,m.capacity};
            const Span args[]={{(const uint8_t*)&map,sizeof(map)},{(const uint8_t*)&pageList,16},
                               {nullptr,0},{nullptr,8}};
            return begin(Mapping,now,0,1,10,3,1,args);
        }
        if (sc==scalar(31,1,0) && a[0].size==8 && word(a[0].p)==35) {
            const unsigned fd=word(a[0].p+4);
            if (fd<14 || fd>15 || !mapped[fd-14]) return next(now,bad);
            selected=fd-14;
            const Unmap unmap{pid,fd,mapped[selected],modules[selected].length};
            const Span arg{(const uint8_t*)&unmap,sizeof(unmap)};
            return begin(Unmapping,now,0,1,11,1,0,&arg);
        }
        if (sc==scalar(0,3,1) || sc==scalar(19,5,1)) {
            const int idx=module(a[in-2],a[in-1]);
            if (idx<0 || a[in].size!=4) return next(now,bad);
            const unsigned i=unsigned(idx), fd=14+i;
            if ((streams&(1u<<i)) || mapped[i]) return next(now,EBUSY);
            if (!append(&fd,4,4)) return next(now,bad);
            streams|=1u<<i; pos[i]=0;
            return next(now,0);
        }
        if (!in || a[0].size<4) return next(now,bad);
        const unsigned i=word(a[0].p)-14;
        if (i>=2 || !(streams&(1u<<i))) return next(now,bad);
        uint64_t bytes=modules[i].length;
        switch (sc) {
        case scalar(3,1,0): streams&=~(1u<<i); break;
        case scalar(4,1,2): {
            if (a[0].size!=8 || a[1].size!=8) return next(now,bad);
            const unsigned requested=word(a[0].p+4);
            if (requested>a[2].size || pos[i]>bytes) return next(now,bad);
            const unsigned remaining=unsigned(bytes-pos[i]);
            const unsigned n=requested<remaining?requested:remaining;
            const unsigned count[]={n,unsigned(n<requested)};
            if (!append(count,8,8) || !append(libs->data(i)+pos[i],n,a[2].size)) return next(now,bad);
            pos[i]+=n; break;
        }
        case scalar(8,1,1):
            if (a[1].size!=4 || !append(&pos[i],4,4)) return next(now,bad);
            break;
        case scalar(9,1,0): {
            if (a[0].size!=12) return next(now,bad);
            const unsigned origin=word(a[0].p+8);
            int64_t at=origin==0?0:origin==1?pos[i]:int64_t(bytes);
            at+=int32_t(word(a[0].p+4));
            if (origin>2 || at<0 || at>int64_t(bytes)) return next(now,bad);
            pos[i]=unsigned(at); break;
        }
        case scalar(10,1,1):
            if (a[1].size!=8 || !append(&bytes,8,8)) return next(now,bad);
            break;
        default: return next(now,unsupported);
        }
        return next(now,0);
    }
    void receive(const uint8_t *data,unsigned n,uint64_t now) {
        // Vendor v2 hints are not completion. Never consume outputs on a
        // partial response, a stale token, or an early wakeup.
        uint64_t token=0;
        if (!data || (n!=12 && n!=16 && n!=24) || call.state!=Call::Sent) { ++ignored; return; }
        __builtin_memcpy(&token,data,8);
        if (token!=call.wire.ctx || (n==24 && word(data+20)!=2)) { ++ignored; return; }
        if (n==24 && word(data+12)!=0 && word(data+12)!=3) { ++early; return; }
        if (call.limit && now>call.limit) { fault(ETIMEDOUT); return; }
        call.status=word(data+8);
        call.state=Call::Done;
    }
    bool advance(uint64_t now) {
        if (call.status) return fault(call.status);
        const auto *mem=grant.base+(phase==Waiting?page:0);
        grant.invalidate(mem,call.used);
        call.state=Call::Free;
        switch (phase) {
        case Attach: return begin(Listen,now,pid,7,5,0,0);
        case Listen: {
            constexpr char uri[]="file:///libadsp_default_listener1_skel.so?adsp_default_listener1_skel_handle_invoke&_modver=1.0";
            const uint32_t sizes[]={sizeof(uri),128};
            const Span args[]={{(const uint8_t*)sizes,8},{(const uint8_t*)uri,sizeof(uri)},{nullptr,8},{nullptr,128}};
            return begin(Open,now,pid,8,2,2,2,args);
        }
        case Open: {
            uint32_t pair[2]{};
            if (!call.output(mem,2,pair,8) || !pair[0] || pair[1]) return fault(EPROTO);
            return begin(Register,now,pid,pair[0],2,0,0);
        }
        case Register: return next(now,UINT32_MAX);
        case Waiting: {
            uint32_t args[4]{};
            if (!call.output(mem,2,args,16) || !call.output(mem,3,body,bodyBytes)) return fault(EPROTO);
            ctx=args[0]; ++reverse;
            return dispatch(now,args[1],args[2],args[3]);
        }
        case Mapping: {
            uint64_t map=0;
            if (!call.output(mem,3,&map,8) || !map || map==UINT64_MAX || map==mapped[1-selected])
                return fault(EPROTO);
            mapped[selected]=map;
            fdOpened|=1u<<selected;
            const unsigned result[]={14+selected,modules[selected].length};
            if (!append(result,8,8)) return fault(EPROTO);
            return next(now,0);
        }
        case Unmapping:
            mapped[selected]=0; fdClosed|=1u<<selected; return next(now,0);
        default: return fault(EPROTO);
        }
    }
    bool pump(QcomGlink &link,QcomGlinkChannel *channel,uint64_t now) {
        if (phase==Failed) return false; // retain the first failure
        if (!live() || link.broken || !channel || !channel->up) return fault(EPIPE);
        if (now>UINT64_MAX-2500) return fault(EOVERFLOW);
        if (call.limit && now>call.limit) return fault(ETIMEDOUT);
        if (call.state==Call::Done && !advance(now)) return false;
        if (call.state!=Call::Pending) return call.state==Call::Sent;
        if (!live() || channel->intent_reply==QcomGlinkIntentDenied) return fault(EIO);
        const int rc=qcom_glink_send(&link,channel,&call.wire,sizeof(Wire));
        if (rc==QcomGlinkAgain) return true;
        if (rc!=QcomGlinkOk) return fault(EIO);
        call.limit=phase==Waiting ? 0 : now+2500;
        call.state=Call::Sent;
        ++sent;
        return true;
    }
};
} // namespace adsp
} // namespace plraudio
