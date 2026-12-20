// SPDX-License-Identifier: BSD-2-Clause-Patent
// Non-registering PLR110 worker entry points. The real C11 FIFO owner, PAS issuer and
// RAM allocator must supply these objects. Nothing here initiates a boot.
#include "PlrMpssGlink.c"
#include "PlrMpssOwner.hpp"
#include "Sm8750Scm.h"


using namespace plrmpss;
// Report the actual allocation size without instantiating a client or opening
// any FIFO. There is no connection to an interrupt, service or startup hook.
extern "C" unsigned plr59_owner_bytes() { return sizeof(Owner); }
extern "C" bool plr59_mpss_auth(unsigned generation, const Sm8750SmcResult *r, uint64_t now) {
    return r && runtime().auth(generation,*r,now);
}
extern "C" bool plr59_dpm(unsigned generation, Endpoint ep, IpaPort ipa,
                           const uint8_t *q, unsigned nq, const uint8_t *a, unsigned na, uint64_t now) {
    return runtime().dpmPair(generation,ep,ipa,q,nq,a,na,now);
}
extern "C" bool plr59_catalog(Owner *o, const uint8_t *bytes, size_t n, plrmcfg::Hash hash) {
    return o && o->bindCatalog(bytes,n,hash);
}
extern "C" bool plr59_oem(Owner *o, const uint8_t *data, size_t bytes) {
    return o && o->bindOem(data,bytes);
}
extern "C" bool plr59_bind(plrrmtfs::QmiServer *s, plrrmtfs::Store *store, plrrmtfs::Lease lease) {
    return s && store && s->bind(*store,lease)==plrrmtfs::Status::Ok;
}
extern "C" bool plr59_attach(Owner *o, PlrMpssGlink *g, uint32_t ap, uint32_t peer, uint64_t ms,
                              plrrmtfs::QmiServer *s, bool exclusive) {
    return o && g && o->attach(runtime(),*g,ap,peer,ms,s,exclusive,runtimeClock);
}
extern "C" bool plr59_poll(Owner *o, uint64_t ms) { return o && o->poll(ms); }
extern "C" bool plr59_request(Owner *o, unsigned kind, uint32_t wait) {
    return o && kind<4 && o->request(Query(kind),wait);
}
extern "C" void plr59_stop(Owner *o) { if (o) o->stop(); }
extern "C" bool plr59_qmux_bind(Owner *o, Qmux *q) { return o && q && o->bindHost(*q); }
extern "C" unsigned plr59_qmux_submit(Qmux *q, unsigned channel, const uint8_t *p, size_t n,
                                      uint32_t wait, Qmux::Reply *out) {
    if (!q || !out) return unsigned(Qmux::Disposition::Invalid);
    return unsigned(q->submit(channel,p,n,wait,*out));
}
extern "C" bool plr59_qmux_take(Qmux *q, unsigned kind, Qmux::Completion *out) {
    return q && out && kind<4 && q->take(Query(kind),*out);
}
