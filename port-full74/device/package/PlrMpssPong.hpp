// SPDX-License-Identifier: BSD-2-Clause-Patent
// One owner thread, one preinitialized MPSS GLINK, one IPCRTR channel.
// The owner supplies the real FIFOs, peer identity, policy and lifetime.
// This adapter never resets a FIFO or invokes Link::poll on the same wire.
#pragma once
#include "PlrMpssLink.hpp"
#include "PongModemQrtr.h"
#include <sys/errno.h>

namespace plrmpss {
struct PongHooks {
    void *ctx;
    // Called at actual TX, including local RMTFS/TFTP answers. No recursion.
    bool (*allow)(void *,uint32_t service,uint32_t local,uint32_t node,uint32_t port,
                  const void *,uint32_t);
    void (*server)(void *,const PongQrtrServer *,bool);
    bool (*receive)(void *,uint32_t local,uint32_t node,uint32_t port,const void *,uint32_t);
    void (*link)(void *,bool);
    uint32_t nativeFirst=0, nativeCount=0; // optional pinned CBQ client range
    void (*clientGone)(void *,uint32_t port)=nullptr;
};

// Zero-initialize in owner storage, never on a kernel stack. Retain through
// destruction of the GLINK instance. All callbacks run on its polling thread.
struct PongTransport {
    PongModemQrtr qrtr;
    uint32_t generation, rejected, denied;
    bool open, broken;
    PlrMpssGlink *wire;
    PlrMpssGlinkChannel *channel;
    PongHooks hooks;
    uint32_t localNode, peerNode;
    bool active, inWire, polling, sending;
    uint8_t announced;
    struct PendingQmi {
        uint32_t local, port;
        uint16_t transaction, message;
    } pending[128];
    uint8_t storage[Link::kStorage];
    uint8_t workspace[PongQrtrHeader+PongQrtrMaxPayload];

    static bool ipcrtr(const PlrMpssGlinkChannel &c) {
        const char name[]="IPCRTR";
        if (!c.used) return false;
        for (unsigned i=0;i<sizeof name;++i) if (c.name[i]!=name[i]) return false;
        return true;
    }
    // Validate all six spans before dereferencing even one device word. A
    // cross-aliased tail or payload can corrupt the opposite FIFO on a kick.
    static bool validWire(const PlrMpssGlink &g) {
        if (g.broken || g.dropped || !g.next_lcid) return false;
        struct Range { uintptr_t start; uint32_t size; };
        const Range ranges[] = {
            {uintptr_t(g.tx.head),4}, {uintptr_t(g.tx.tail),4},
            {uintptr_t(g.rx.head),4}, {uintptr_t(g.rx.tail),4},
            {uintptr_t(g.tx.data),g.tx.length}, {uintptr_t(g.rx.data),g.rx.length}
        };
        for (unsigned i=0;i<6;++i) {
            const auto &a=ranges[i];
            if (!a.start || a.start>UINTPTR_MAX-a.size) return false;
            if (i<4 ? (a.start&3)!=0 :
                (a.size<256 || a.size>0x100000 || (a.size&7)!=0)) return false;
            for (unsigned j=0;j<i;++j) {
                const auto &b=ranges[j];
                if (a.start<b.start+b.size && b.start<a.start+a.size) return false;
            }
        }
        for (unsigned i=0;i<2;++i) {
            const auto &f=i ? g.rx : g.tx;
            const uint32_t head=*f.head,tail=*f.tail;
            if (((head|tail)&7) || head>=f.length || tail>=f.length) return false;
        }
        return true;
    }
    bool attach(PlrMpssGlink &g,uint32_t local,uint32_t peer,const PongHooks &h,
                bool enabled=false) {
        if (!enabled || wire || active || broken || !validWire(g) ||
            local>=kControl || peer>=kControl || local==peer ||
            !h.allow || !h.server || !h.receive || !h.link ||
            h.nativeCount>256 || (h.nativeCount && (!h.nativeFirst ||
            h.nativeFirst>kControl-h.nativeCount))) return false;
        for (uint32_t i=0;i<h.nativeCount;++i) {
            const uint32_t port=h.nativeFirst+i;
            if (port==0x102 || port==0x130 || port==0x131 || filePort(port) ||
                (port>=0x5001 && port<=0x5004)) return false;
        }
        for (const auto &c:g.channel) if (ipcrtr(c)) return false;
        const PongModemQrtrOps ops{transmit,server,receive,link};
        if (!pong_modem_qrtr_init(&qrtr,local,workspace,sizeof workspace,&ops,this)) return false;
        const PlrMpssGlinkClient client{state,packet};
        channel=plr_mpss_glink_channel(&g,"IPCRTR",17408,10,storage,&client,this,1);
        if (!channel) return false;
        hooks=h; wire=&g; localNode=local; peerNode=peer; active=true;
        return true;
    }
    bool online() const {
        return active && !broken && open && wire && !wire->broken && !wire->dropped &&
            channel && channel->up && qrtr.hello_received && qrtr.hello_sent &&
            qrtr.remote_node==peerNode;
    }
    static bool filePort(uint32_t p) {
        return p==0x4003 || p==0x4004 || (p>=0x4010 && p<=0x4013);
    }
    static uint8_t localBit(uint32_t service,uint32_t instance,uint32_t local) {
        if (service==14 && instance==1 && local==0x102) return 1;
        if (service==4096 && instance==1 && local==0x4003) return 2;
        if (service==4096 && instance==3 && local==0x4004) return 4;
        return 0;
    }
    static bool supported(uint32_t s) {return s==2 || s==3 || s==11 || s==0x1a;}
    bool clientPort(uint32_t local,uint32_t service=0) const {
        if (hooks.nativeCount && local>=hooks.nativeFirst &&
            local-hooks.nativeFirst<hooks.nativeCount) return !service || supported(service);
        if (hooks.nativeCount && (local==0x130 || local==0x131)) return !service || service==3;
        if (local<0x5001 || local>0x5004) return false;
        const uint32_t ids[]={11,2,3,0x1a};
        return !service || service==ids[local-0x5001];
    }
    uint32_t localService(uint32_t local) const {
        if (local==0x102 && (announced & 1)) return 14;
        if ((local==0x4003 && (announced & 2)) || (local==0x4004 && (announced & 4)) ||
            (local>=0x4010 && local<=0x4013 && (announced & 6))) return 4096;
        return 0;
    }
    const PongQrtrServer *endpoint(uint32_t port) const {
        for (uint32_t i=0;i<qrtr.server_count;++i)
            if (qrtr.servers[i].node==peerNode && qrtr.servers[i].port==port) return &qrtr.servers[i];
        return nullptr;
    }
    static bool query(uint32_t service,const uint8_t *p,uint32_t n) {
        using namespace detail;
        if ((n!=7 && n!=18) || p[0] || !u16(p+1) || u16(p+5)!=n-7) return false;
        const auto msg=u16(p+3);
        if (service==0x1a) return msg==0x21 &&
            (n==7 || (p[7]==0x10 && u16(p+8)==8 && u32(p+10)==4));
        return n==7 && ((service==11 && (msg==kCardStatus || msg==kSlotStatus)) ||
               (service==2 && msg==0x25) || (service==3 && msg==0x24));
    }
    static bool answer(uint32_t service,const uint8_t *p,uint32_t n) {
        using namespace detail;
        if (service==4096)
            return n>=4 && n<=4004 && !p[0] && (p[1]==3 || p[1]==5 || p[1]==6);
        return service==14 && n>=14 && n<=25 && p[0]==2 && u16(p+5)==n-7 &&
            p[7]==2 && u16(p+8)==4 && u16(p+10)<=1;
    }
    // Reserve before sending. A refused GLINK send never consumes a slot.
    PendingQmi *slot(uint32_t local,uint32_t port,uint16_t tx,bool allocate) {
        PendingQmi *freeSlot=nullptr;
        for (auto &v:pending) {
            if (!v.local) freeSlot=&v;
            if (v.local==local && v.port==port && v.transaction==tx)
                return allocate ? nullptr : &v;
        }
        return allocate ? freeSlot : nullptr;
    }
    void forget(uint32_t local,uint32_t port,uint16_t tx) {
        // Timeout and notification retire only the application transaction.
        // Pong keeps the physical receipt until the corresponding RX, actual
        // RESUME, endpoint retirement or link loss. No timer grants credit.
        if (auto *v=slot(local,port,tx,false)) *v={};
    }
    bool receiptAvailable(uint32_t local,uint32_t port,uint16_t tx) const {
        // The pinned engine records the receipt just after successful emit.
        // Its single serialized writer must reserve room before actual TX.
        bool freeSlot=false;
        for (const auto &r:qrtr.qmi_receipts) {
            if (!r.used) freeSlot=true;
            else if (r.from==local && r.node==peerNode && r.port==port && r.transaction==tx)
                return false;
        }
        return freeSlot;
    }
    int announce(uint32_t service,uint32_t instance,uint32_t local) {
        if (!active || broken) return ENETDOWN;
        if (!localBit(service,instance,local) || !hooks.clientGone) return EPERM;
        return pong_modem_qrtr_register(&qrtr,service,instance,local);
    }
    // DEL_CLIENT invalidates the local client use. Remove any matching
    // responder too so later NEW_LOOKUPs cannot reannounce a stale lease.
    void clearLocal(uint32_t local) {
        for (auto &v:pending) if (v.local==local) v={};
        for (uint32_t i=0;i<qrtr.local_count;++i) if (qrtr.local_servers[i].port==local) {
            const auto &e=qrtr.local_servers[i];
            announced&=uint8_t(~localBit(e.service,e.instance,e.port));
            const auto last=--qrtr.local_count;
            qrtr.local_servers[i]=qrtr.local_servers[last];
            const bool dirty=qrtr.local_dirty & (1u<<last);
            qrtr.local_dirty&=~((1u<<last)|(1u<<i));
            if (dirty && i!=last) qrtr.local_dirty|=1u<<i;
            break;
        }
    }
    int retire(uint32_t local) {
        if (!online()) return ENETDOWN;
        if (!clientPort(local) && !localService(local)) return EPERM;
        if (inWire || sending) return EAGAIN;
        return pong_modem_qrtr_delete_client(&qrtr,local);
    }
    int send(uint32_t local,uint32_t node,uint32_t port,const void *data,uint32_t n) {
        if (!online()) return ENETDOWN;
        if (inWire || sending) return EAGAIN;
        if (!data || !n || n>4004 || node!=peerNode || !detail::portOK(port)) return EINVAL;
        const auto *p=static_cast<const uint8_t *>(data);
        const auto service=localService(local);
        const auto *ep=endpoint(port);
        if (service ? !answer(service,p,n) :
            (!ep || !clientPort(local,ep->service) || !query(ep->service,p,n))) return EPERM;
        return pong_modem_qrtr_send(&qrtr,local,node,port,data,n);
    }
    // Also constrain sends made directly by the native Pong service using
    // its PongModemQrtr pointer. Only the owner has a GLINK TX capability.
    int write(const uint8_t *p,uint32_t n) {
        using namespace detail;
        if (!active || broken || !open || !validWire(*wire)) return ENETDOWN;
        // A nested raw Pong emit may have replaced the shared workspace.
        // Fail the outer operation too rather than queueing unchecked bytes.
        if (sending) {broken=true;return EPERM;}
        if (inWire) return EAGAIN; // leave GLINK room for RX_DONE
        if (p!=workspace || n<36 || n>17408 || u32(p)!=1 || u32(p+8)!=localNode) return EINVAL;
        const auto type=u32(p+4),local=u32(p+12),size=u32(p+20),node=u32(p+24),port=u32(p+28);
        if (!size || size>n-32 || ((size+3u)&~3u)!=n-32 || u32(p+16)>1) return EINVAL;
        const uint8_t *body=p+32;
        PendingQmi *request=nullptr;
        uint8_t grant=0;
        if (type==1) {
            if (!online() || node!=peerNode || !portOK(port)) return EPERM;
            uint32_t service=localService(local);
            if (service) {
                if (!answer(service,body,size)) return EPERM;
            } else {
                const auto *ep=endpoint(port);
                if (!ep || !clientPort(local,ep->service) || !query(ep->service,body,size)) return EPERM;
                service=ep->service;
                request=slot(local,port,u16(body+1),true);
                if (!request || !receiptAvailable(local,port,u16(body+1))) return EAGAIN;
            }
            sending=true;
            const bool ok=hooks.allow(hooks.ctx,service,local,node,port,body,size);
            sending=false;
            if (!ok || !online()) return EPERM;
        } else {
            if (size!=20 || u32(body)!=type || u32(p+16)) return EPERM;
            if (type==7) {
                if (!online() || node!=peerNode || !portOK(port) || !portOK(local) ||
                    u32(body+4)!=localNode || u32(body+8)!=local) return EPERM;
            } else {
                if (local!=kControl || port!=kControl) return EPERM;
                if (type==2) {
                    if (qrtr.hello_sent || (node!=peerNode && node!=kBroadcast)) return EPERM;
                } else if (!online() || node!=peerNode) return EPERM;
                else if (type==4) {
                    grant=localBit(u32(body+4),u32(body+8),u32(body+16));
                    if (!grant || !hooks.clientGone || u32(body+12)!=localNode) return EPERM;
                } else if (type==6) {
                    const auto old=u32(body+8);
                    if (u32(body+4)!=localNode || (!clientPort(old) && !localService(old))) return EPERM;
                } else if (type!=10) return EPERM;
            }
        }
        sending=true;
        const int rc=plr_mpss_glink_send(wire,channel,p,n);
        sending=false;
        if (rc==PlrMpssGlinkAgain) return EAGAIN;
        if (rc==PlrMpssGlinkTooBig) return EMSGSIZE;
        if (rc!=PlrMpssGlinkOk) {broken=true;return EIO;}
        announced|=grant;
        if (request) *request={local,port,u16(body+1),u16(body+3)};
        if (type==6) clearLocal(u32(body+8));
        return 0;
    }
    static int transmit(void *ctx,const void *data,uint32_t n) {
        auto &s=*static_cast<PongTransport *>(ctx);
        const int rc=s.write(static_cast<const uint8_t *>(data),n);
        if (rc==EPERM) ++s.denied;
        return rc;
    }
    static bool receive(void *ctx,uint32_t local,uint32_t node,uint32_t port,
                        const void *data,uint32_t n) {
        auto &s=*static_cast<PongTransport *>(ctx);
        if (!s.online() || node!=s.peerNode || !s.inWire) return false;
        if (!s.localService(local)) {
            using namespace detail;
            const auto *ep=s.endpoint(port);
            const auto *p=static_cast<const uint8_t *>(data);
            if (!ep || !s.clientPort(local,ep->service) || n<7 || u16(p+5)!=n-7) return false;
            const uint16_t msg=u16(p+3);
            if (p[0]==2) {
                const uint16_t tx=u16(p+1);
                auto *v=s.slot(local,port,tx,false);
                if (!v || v->message!=msg) return false;
                // A valid outer SDU can still have an invalid status TLV.
                // Let the consumer commit first. It can invalidate its route
                // or link during the callback, so never clear a changed slot.
                const auto before=s.generation;
                if (!s.hooks.receive(s.hooks.ctx,local,node,port,data,n)) return false;
                if (s.generation==before && s.online() && v->local==local && v->port==port &&
                    v->transaction==tx && v->message==msg) *v={};
                return true;
            } else if (p[0]!=4 || ep->service!=11 || (msg!=0x32 && msg!=0x48)) return false;
        }
        return s.hooks.receive(s.hooks.ctx,local,node,port,data,n);
    }
    void clearPort(uint32_t port) {
        for (auto &v:pending) if (v.port==port) v={};
        for (auto &v:qrtr.qmi_receipts) if (v.used && v.port==port) v={};
        for (auto &v:qrtr.tx_flow) if (v.used && v.port==port) v={};
        uint32_t kept=0;
        for (uint32_t i=0;i<qrtr.resume_count;++i)
            if (qrtr.pending_resume[i].destination_port!=port)
                qrtr.pending_resume[kept++]=qrtr.pending_resume[i];
        qrtr.resume_count=kept;
    }
    static void server(void *ctx,const PongQrtrServer *ep,bool added) {
        auto &s=*static_cast<PongTransport *>(ctx);
        if (!added) s.clearPort(ep->port);
        s.hooks.server(s.hooks.ctx,ep,added);
    }
    static void link(void *ctx,bool up) {
        auto &s=*static_cast<PongTransport *>(ctx);
        s.generation=detail::next(s.generation);
        if (!up) {
            s.announced=0;
            s.qrtr.local_count=s.qrtr.local_dirty=0;
            for (auto &v:s.pending) v={};
            Link::wipe(s.workspace,sizeof s.workspace);
        }
        s.hooks.link(s.hooks.ctx,up);
    }
    static void state(void *ctx,PlrMpssGlinkChannel *c,int up) {
        auto &s=*static_cast<PongTransport *>(ctx);
        if (c!=s.channel || !s.active) return;
        s.open=up!=0;
        if (!up) {
            pong_modem_qrtr_disconnect(&s.qrtr);
            s.qrtr.local_count=s.qrtr.local_dirty=0;
            Link::wipe(s.storage,sizeof s.storage);
        }
    }
    // Pong handles server deletion, but v1 DEL_CLIENT can independently
    // retire a remote port. Never keep an old route at a reassigned port.
    void remove(uint32_t port) {
        clearPort(port);
        if (hooks.clientGone) hooks.clientGone(hooks.ctx,port);
        for (uint32_t i=0;i<qrtr.server_count;++i) if (qrtr.servers[i].port==port) {
            const auto old=qrtr.servers[i];
            qrtr.servers[i]=qrtr.servers[--qrtr.server_count];
            hooks.server(hooks.ctx,&old,false);
            break;
        }
    }
    // Validate the QMI envelope before Pong matches a flow receipt. The
    // service-specific parser still owns every result and payload decision.
    static bool response(const uint8_t *p,uint32_t n,uint32_t service) {
        using namespace detail;
        if (n<7 || u16(p+5)!=n-7) return false;
        const uint16_t msg=u16(p+3);
        const bool indication=p[0]==4 && service==11 && (msg==0x32 || msg==0x48);
        if (!indication && (p[0]!=2 || !u16(p+1))) return false;
        Cursor c{p+7,n-7};
        bool result=false;
        while (c.remaining) {
            const auto *t=c.take(3);
            if (!t) return false;
            const auto length=u16(t+1);
            const auto *v=c.take(length);
            if (!v) return false;
            if (*t==2) {
                if (result || indication || length!=4 || u16(v)>1 ||
                    ((u16(v)==0)!=(u16(v+2)==0))) return false;
                result=true;
            }
        }
        return indication || result;
    }
    bool ingest(const uint8_t *p,uint32_t n) {
        using namespace detail;
        if (!inWire || !active || broken || !open || n<36 || n>17408 || u32(p)!=1 ||
            u32(p+8)!=peerNode || u32(p+16)>1) return false;
        const uint32_t type=u32(p+4),from=u32(p+12),size=u32(p+20),
            node=u32(p+24),to=u32(p+28);
        if (!size || size>n-32 || (n-32!=size && n-32!=((size+3u)&~3u)) ||
            (node!=localNode && node!=kBroadcast)) return false;
        const auto *body=p+32;
        if (type==1) {
            if (!online() || node!=localNode || !portOK(from)) return false;
            if (!localService(to)) {
                const auto *ep=endpoint(from);
                if (!ep || !clientPort(to,ep->service) || !response(body,size,ep->service)) return false;
            }
        } else {
            if (size<4 || u32(body)!=type || u32(p+16)) return false;
            if (type==7) {
                if (!online() || node!=localNode || (size!=12 && size!=20) ||
                    u32(body+4)!=peerNode || !portOK(u32(body+8)) ||
                    (from!=kControl && from!=u32(body+8)) ||
                    (to!=kControl && !clientPort(to) && !localService(to))) return false;
                const auto *ep=endpoint(u32(body+8));
                if (to!=kControl && !localService(to) && (!ep || !clientPort(to,ep->service)))
                    return false;
            } else {
                if (from!=kControl || to!=kControl) return false;
                if (type!=2 && !qrtr.hello_received) return false;
                if (type==4 || type==5) {
                    if (size!=20) return false;
                    const auto id=u32(body+4),instance=u32(body+8),port=u32(body+16);
                    if (type==4 && !(id|instance|u32(body+12)|port)) return true;
                    if (!id || u32(body+12)!=peerNode || !portOK(port)) return false;
                    const auto *ep=endpoint(port);
                    if (type==5 && (!ep || id!=ep->service || instance!=ep->instance)) return false;
                    // DPM is discovery-only. The IPA owner must supply the
                    // observed OPEN pair. No DPM method is permitted on TX.
                    if (!supported(id) && id!=0x2f) {
                        if (type==4 && ep) remove(port);
                        return true;
                    }
                } else if (type==6) {
                    if ((size!=12 && size!=20) || u32(body+4)!=peerNode ||
                        !portOK(u32(body+8))) return false;
                    remove(u32(body+8));
                    return true;
                } else if (type==10) {
                    if (size!=20) return false;
                } else if ((type!=2 && type!=3 && type!=8) || (size!=4 && size!=20)) return false;
            }
        }
        const int rc=pong_modem_qrtr_receive(&qrtr,p,n);
        if (rc==ENOBUFS) broken=true;
        return !rc || rc==EAGAIN;
    }
    static void packet(void *ctx,PlrMpssGlinkChannel *c,const uint8_t *p,uint32_t n) {
        auto &s=*static_cast<PongTransport *>(ctx);
        const uintptr_t off=reinterpret_cast<uintptr_t>(p)-reinterpret_cast<uintptr_t>(s.storage);
        if (c!=s.channel || off>=sizeof s.storage || n>sizeof s.storage-off) {
            s.broken=true;
            return;
        }
        if (!s.inWire || !s.ingest(p,n)) ++s.rejected;
        Link::wipe(s.storage+off,n);
    }
    void stop() {
        if (!active) return;
        active=open=false;
        pong_modem_qrtr_disconnect(&qrtr);
        qrtr.local_count=qrtr.local_dirty=0;
        Link::wipe(storage,sizeof storage);
        Link::wipe(workspace,sizeof workspace);
    }
    bool poll() {
        if (polling || sending || !active) return false;
        polling=true;
        if (!validWire(*wire) || !ipcrtr(*channel) || channel->context!=this) broken=true;
        for (const auto &c:wire->channel) if (&c!=channel && ipcrtr(c)) broken=true;
        if (!broken) {
            inWire=true;
            const int rc=plr_mpss_glink_poll(wire);
            inWire=false;
            if (rc<0 || wire->dropped || wire->broken) broken=true;
        }
        // A BYE invalidates owner permission immediately. Do not issue
        // another HELLO from the tail of the very same poll.
        if (active && !broken && open && (!generation || qrtr.hello_received)) {
            const int rc=pong_modem_qrtr_poll(&qrtr);
            if (rc && rc!=EAGAIN) broken=true;
        }
        if (broken) stop();
        polling=false;
        return active;
    }
};
} // namespace plrmpss
