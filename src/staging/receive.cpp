// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "PlrReceive.hpp"
using namespace plrstage;
bool plr_ingress_init(Receiver &r,const Span *s,unsigned count,const vr_crypto &c){return r.init(s,count,c);}
bool plr_ingress_part(Receiver &r,unsigned i,uint32_t off,const uint8_t *p,size_t n){return r.consume(i,off,p,n);}
bool plr_ingress_end(Receiver &r,Storage &s){return r.finish(s);}
