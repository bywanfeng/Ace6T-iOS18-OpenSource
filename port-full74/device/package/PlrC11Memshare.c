/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include "PlrC11Memshare.h"

#define MIB (1024u * 1024u)
#define PAGE_BYTES 4096u

/* Conservative low DDR exclusions from both C11 DTBs and the Mu low map.
 * The remaining addresses are NOT automatically free. See bind(). */
static const PlrMsRange reserved[] = {
    {0x80000000,0x01400000}, {0x81a00000,0x00060000},
    {0x81c00000,0x000f4000}, {0x81cff000,0x00779000},
    {0x824a0000,0x00160000}, {0x82700000,0x02100000},
    {0x84a00000,0x05f80000}, {0x8aa00000,0x1a400000},
    {0xa7000000,0x1b240000}, {0xd4e23000,0x002dd000},
    {0xd63d0000,0x00800000}, {0xd6e00000,0x00e00000},
    {0xd8000000,0x03a00000}, {0xf3800000,0x04000000},
    {0xf7c00000,0x07700000}, {0xff800000,0x00800000}
};

static int aligned(const void *p, size_t n) {
    return p && ((uintptr_t)p % n) == 0;
}
static int span(const void *p, size_t n) {
    return p && n && n <= ~(uintptr_t)0 - (uintptr_t)p;
}
static int apart(const void *a, size_t n, const void *b, size_t m) {
    return span(a,n) && span(b,m) &&
        ((uintptr_t)a+n <= (uintptr_t)b || (uintptr_t)b+m <= (uintptr_t)a);
}
#define VALID(P,T) (aligned((P),_Alignof(T)) && span((P),sizeof(T)))
static uint32_t maximum(uint32_t client) {
    switch (client) {
        case 1: return 5*MIB;
        case 5: return 16*MIB;
        case 6: return 4*MIB;
        case 7: case 8: return MIB;
        default: return 0; /* GPS and FTM have no positive allocation in C11. */
    }
}
static uint32_t owners(uint32_t client) {
    return client == 1 ? PlrMsMss : PlrMsAp | PlrMsMss;
}
static uint32_t proof(uint32_t client) {
    return PlrMsDynamic | PlrMsPinned | PlrMsDmaReachable | PlrMsMapChecked |
           (client == 5 ? PlrMsQmcPool : 0);
}
static int source_valid(const PlrMsSource *p) {
    return p->generation && p->session && p->edge == 1 && p->observed &&
           p->observed < p->expires &&
           p->node && p->node < 0xfffffffeu && p->peerPort && p->peerPort < 0xfffffffeu &&
           p->localPort && p->localPort < 0xfffffffeu &&
           p->service == PlrMsService && p->instance == PlrMsInstance;
}
static int same_source(const PlrMsSource *a, const PlrMsSource *b) {
    return a->generation == b->generation && a->session == b->session && a->expires == b->expires &&
           a->edge == b->edge && a->node == b->node && a->peerPort == b->peerPort &&
           a->localPort == b->localPort && a->service == b->service && a->instance == b->instance;
}
static int current(PlrMsState *s, const PlrMsSource *p) {
    if (s->blocked || !same_source(&s->source,p)) return 0;
    if (p->observed >= s->source.expires) {
        s->blocked = 1;
        return 0;
    }
    if (!source_valid(p) || p->observed < s->source.observed) return 0;
    s->source.observed = p->observed;
    return 1;
}
static int same_range(PlrMsRange a, PlrMsRange b) {
    return a.base == b.base && a.bytes == b.bytes;
}
static int physical(PlrMsRange p) {
    return p.base >= 0x80000000u && p.base < (1ULL << 32) && p.bytes &&
           p.bytes <= (1ULL << 32) - p.base && !((p.base | p.bytes) & (PAGE_BYTES-1));
}
static int intersects(PlrMsRange a, PlrMsRange b) {
    return a.base < b.base+b.bytes && b.base < a.base+a.bytes;
}
static int window_ok(const PlrMsWindow *w, uint64_t gen) {
    if (w->generation != gen || !w->mapId || !w->windowId || w->evidence != proof(w->client) ||
        !physical(w->region) || w->region.bytes > maximum(w->client)) return 0;
    if (w->client == 5 && (w->region.base % (4*MIB))) return 0;
    for (size_t i=0; i<sizeof(reserved)/sizeof(*reserved); ++i)
        if (intersects(w->region,reserved[i])) return 0;
    return 1;
}
int plr_ms_bind(PlrMsState *s, const PlrMsSource *src, const PlrMsWindow *w, size_t n,
                const PlrMsRange *deny, size_t nr) {
    if (!VALID(s,PlrMsState) || !VALID(src,PlrMsSource) || !n || n > PlrMsSlots ||
        !nr || nr > 256 || !aligned(w,_Alignof(PlrMsWindow)) || !aligned(deny,_Alignof(PlrMsRange)) ||
        !apart(s,sizeof(*s),src,sizeof(*src)) || !apart(s,sizeof(*s),w,n*sizeof(*w)) ||
        !apart(s,sizeof(*s),deny,nr*sizeof(*deny)) || !source_valid(src) || s->count > PlrMsSlots ||
        s->pending.ticket || s->blocked || src->generation <= s->source.generation ||
        src->session == s->source.session || src->observed < s->source.observed) return 0;
    for (size_t i=0; i<s->count; ++i)
        if (s->slots[i].loanId) return 0;
    for (size_t i=0; i<n; ++i) {
        if (!window_ok(w+i,src->generation) || w[i].mapId != w[0].mapId) return 0;
        for (size_t j=0; j<i; ++j)
            if (w[i].client == w[j].client || w[i].windowId == w[j].windowId ||
                intersects(w[i].region,w[j].region)) return 0;
        for (size_t k=0; k<nr; ++k)
            if (!physical(deny[k]) || intersects(w[i].region,deny[k])) return 0;
    }
    *s = (PlrMsState){0};
    s->source = *src;
    s->count = (uint32_t)n;
    for (size_t i=0; i<n; ++i) {
        s->slots[i].window = w[i];
        s->slots[i].next = w[i].region.base;
    }
    return 1;
}

static uint16_t get16(const uint8_t *b) {
    return (uint16_t)((uint32_t)b[0] | (uint32_t)b[1] << 8);
}
static uint32_t get32(const uint8_t *b) {
    return (uint32_t)get16(b) | (uint32_t)get16(b+2) << 16;
}
static void put(uint8_t *b, uint64_t v, unsigned n) {
    while (n--) { *b++ = (uint8_t)v; v >>= 8; }
}

/* C11 qmi_handle_init has a 32-byte body budget. One extent only, and
 * require explicit processor/client even where the schema marks them
 * optional. No alignment enum fits after the 28 mandatory allocation bytes.
 * The contiguous flag may be 0 or 1, but all eligible loans are contiguous. */
static int decode(const uint8_t *b, size_t n, PlrMsPlan *p) {
    const uint8_t *field[6] = {0};
    if (n < 7 || n > PlrMsInput || *b || get16(b+5) != n-7) return 0;
    p->transaction = get16(b+1);
    p->op = get16(b+3);
    if (!p->transaction || p->op < PlrMsAlloc || p->op > PlrMsQuery) return 0;
    for (size_t i=7; i<n; ) {
        if (n-i < 3) return 0;
        const unsigned tag = b[i];
        const size_t len = get16(b+i+1);
        i += 3;
        if (len > n-i) return 0;
        unsigned pos;
        if (tag >= 1 && tag <= 4) pos = tag-1;
        else if (tag == 16 || tag == 17) pos = tag-12;
        else return 0;
        if (field[pos]) return 0;
        if (p->op == PlrMsAlloc) {
            if (pos == 5 || (pos == 4 ? len != 1 || b[i] > 1 : len != 4)) return 0;
        } else if (p->op == PlrMsFree) {
            if (pos == 0 ? (len != 13 || b[i] != 1) : (pos < 4 || len != 4)) return 0;
        } else if ((pos != 0 && pos != 4) || len != 4) return 0;
        field[pos] = b+i;
        i += len;
    }
    if (!field[0]) return 0;
    if (p->op == PlrMsAlloc) {
        if (!field[1] || !field[2] || !field[3] || get32(field[2])) return 0;
        p->client = get32(field[1]);
        p->bytes = get32(field[0]);
        p->sequence = get32(field[3]);
    } else if (p->op == PlrMsFree) {
        if (!field[4] || !field[5] || get32(field[5])) return 0;
        p->client = get32(field[4]);
        p->range.base = get32(field[0]+1) | (uint64_t)get32(field[0]+5) << 32;
        p->bytes = get32(field[0]+9);
    } else {
        if (!field[4] || get32(field[4])) return 0;
        p->client = get32(field[0]);
    }
    return maximum(p->client) && (p->op == PlrMsQuery || (p->bytes && p->bytes <= maximum(p->client)));
}
static uint64_t pages(uint32_t bytes) {
    return ((uint64_t)bytes+PAGE_BYTES-1) & ~(uint64_t)(PAGE_BYTES-1);
}
static PlrMsSlot *find_slot(PlrMsState *s, uint32_t client) {
    if (s->count > PlrMsSlots) return NULL;
    for (size_t i=0; i<s->count; ++i) {
        PlrMsSlot *slot = &s->slots[i];
        const PlrMsWindow *w = &slot->window;
        if (w->client == client && window_ok(w,s->source.generation) &&
            slot->next >= w->region.base && slot->next <= w->region.base+w->region.bytes)
            return slot;
    }
    return NULL;
}
int plr_ms_begin(PlrMsState *s, const PlrMsSource *src, const uint8_t *b, size_t n, PlrMsPlan *out) {
    if (!VALID(s,PlrMsState) || !VALID(src,PlrMsSource) || !VALID(out,PlrMsPlan) ||
        !apart(s,sizeof(*s),out,sizeof(*out)) || !apart(s,sizeof(*s),src,sizeof(*src)) ||
        !apart(src,sizeof(*src),out,sizeof(*out)) || !apart(b,n,s,sizeof(*s)) ||
        !apart(b,n,out,sizeof(*out)) || !apart(b,n,src,sizeof(*src))) return 0;
    *out = (PlrMsPlan){0};
    PlrMsPlan p = {0};
    if (!current(s,src) || s->pending.ticket ||
        !decode(b,n,&p)) return 0;
    uint8_t *seen = &s->seen[p.transaction/8];
    const uint8_t bit = (uint8_t)(1u << (p.transaction%8));
    if (*seen & bit) return 0;
    /* Consume every structurally accepted request, including an unavailable
     * window. It must not become valid merely because a loan completed. */
    *seen |= bit;
    PlrMsSlot *slot = find_slot(s,p.client);
    if (!slot) return 0;
    const PlrMsRange region = slot->window.region;
    if (p.op == PlrMsFree) {
        if (!slot->loanId || slot->base != p.range.base || slot->bytes != p.bytes) return 0;
        p.range.bytes = pages(slot->bytes);
        p.loanId = slot->loanId;
        p.sequence = slot->sequence;
    } else {
        if (slot->loanId || slot->next == region.base+region.bytes) return 0;
        p.range.base = slot->next;
        p.range.bytes = region.base+region.bytes-slot->next;
        if (p.op == PlrMsAlloc && (pages(p.bytes) > p.range.bytes ||
            (slot->next != region.base && p.sequence <= slot->sequence))) return 0;
    }
    if (!physical(p.range)) return 0;
    p.owners = owners(p.client);
    p.mapId = slot->window.mapId;
    p.windowId = slot->window.windowId;
    p.source = s->source;
    p.ticket = ++s->issued;
    *out = s->pending = p;
    return 1;
}

static int same_plan(const PlrMsPlan *p, const PlrMsPlan *r) {
    return same_source(&p->source,&r->source) && p->source.observed == r->source.observed &&
        p->ticket == r->ticket &&
        p->mapId == r->mapId && p->windowId == r->windowId && p->client == r->client &&
        p->sequence == r->sequence && p->transaction == r->transaction && p->op == r->op &&
        same_range(p->range,r->range) && p->loanId == r->loanId &&
        p->bytes == r->bytes && p->owners == r->owners;
}
static int accept(PlrMsState *s, const PlrMsPlan *p, const PlrMsReceipt *r) {
    PlrMsSlot *slot = find_slot(s,p->client);
    if (!slot || !same_plan(p,&r->forPlan) || !physical(r->pages) ||
        r->completed < p->source.observed || r->completed > s->source.observed ||
        r->pages.base < p->range.base || r->pages.base+r->pages.bytes > p->range.base+p->range.bytes ||
        p->mapId != slot->window.mapId || p->windowId != slot->window.windowId) return 0;
    uint32_t required = proof(p->client);
    const int shared = (p->owners & PlrMsAp) != 0;
    if (p->op == PlrMsQuery) {
        return !r->loanId && r->from == PlrMsAp && r->to == PlrMsAp &&
            r->permission == PlrMsApReturned && r->evidence == (required | PlrMsMeasured);
    }
    if (r->pages.bytes != pages(p->bytes) || !r->loanId) return 0;
    if (p->op == PlrMsAlloc) {
        required |= PlrMsZeroed | PlrMsCoherent | PlrMsAssigned;
        if (shared) required |= PlrMsRegistered;
        if (r->evidence != required || r->loanId <= s->lastLoan || slot->loanId ||
            r->from != PlrMsAp || r->to != p->owners || r->permission != PlrMsRW) return 0;
        slot->base = r->pages.base;
        slot->bytes = p->bytes;
        slot->sequence = p->sequence;
        s->lastLoan = slot->loanId = r->loanId;
        /* Never reuse returned addresses within one generation (stale free). */
        slot->next = r->pages.base+r->pages.bytes;
        return 1;
    }
    required |= PlrMsQuiesced | PlrMsReturned | PlrMsReleased;
    if (shared) required |= PlrMsUnregistered;
    if (p->op != PlrMsFree || r->evidence != required || r->loanId != slot->loanId ||
        r->from != p->owners || r->to != PlrMsAp || r->permission != PlrMsApReturned ||
        !same_range(p->range,r->pages)) return 0;
    slot->base = 0;
    slot->loanId = 0;
    slot->bytes = 0;
    return 1;
}

static void encode(const PlrMsPlan *p, const PlrMsReceipt *r, PlrMsReply *reply) {
    uint8_t *b = reply->data;
    b[0] = 2;
    put(b+1,p->transaction,2);
    put(b+3,p->op,2);
    b[7] = 2;
    put(b+8,4,2);
    size_t n = 14;
    if (!r) {
        put(b+10,1,2);
        put(b+12,p->op == PlrMsAlloc ? 2 : 3,2);
    } else if (p->op != PlrMsFree) {
        b[14] = 16;
        put(b+15,4,2);
        put(b+17,p->op == PlrMsAlloc ? p->sequence : r->pages.bytes,4);
        n = 21;
        if (p->op == PlrMsAlloc) {
            b[21] = 17;
            put(b+22,13,2);
            b[24] = 1;
            put(b+25,r->pages.base,8);
            put(b+33,p->bytes,4);
            n = PlrMsOutput;
        }
    }
    put(b+5,n-7,2);
    reply->size = (uint8_t)n;
}

int plr_ms_finish(PlrMsState *s, const PlrMsSource *src, uint64_t ticket,
                  const PlrMsReceipt *r, PlrMsReply *out) {
    if (!VALID(s,PlrMsState) || !VALID(src,PlrMsSource) || !VALID(out,PlrMsReply) ||
        !apart(s,sizeof(*s),out,sizeof(*out)) || !apart(src,sizeof(*src),out,sizeof(*out)) ||
        !apart(src,sizeof(*src),s,sizeof(*s)) ||
        (r && (!VALID(r,PlrMsReceipt) || !apart(r,sizeof(*r),out,sizeof(*out)) ||
               !apart(r,sizeof(*r),s,sizeof(*s)) || !apart(r,sizeof(*r),src,sizeof(*src))))) return PlrMsDrop;
    *out = (PlrMsReply){0};
    PlrMsPlan *p = &s->pending;
    if (!current(s,src) || !ticket || p->ticket != ticket) return PlrMsDrop;
    if (r && !accept(s,p,r)) {
        plr_ms_invalidate(s);
        return PlrMsDrop;
    }
    encode(p,r,out);
    *p = (PlrMsPlan){0};
    return r ? PlrMsSuccess : PlrMsFailure;
}
void plr_ms_invalidate(PlrMsState *s) {
    if (VALID(s,PlrMsState)) s->blocked = 1;
}
