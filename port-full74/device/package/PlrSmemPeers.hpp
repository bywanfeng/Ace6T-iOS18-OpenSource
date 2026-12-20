// SPDX-License-Identifier: BSD-2-Clause-Patent
// Passive per-sample SMEM comparison for PLR110. No MMIO, new mapping, lock,
// wait, address reporting, item payload, cached list or restart ACK.
// These are metadata observations only, never a transport or readiness gate.
#pragma once
#include "PlrMpssSnapshot.hpp"

namespace plrmpss {
namespace peers {
enum Status : unsigned {
    Complete = 0, Window, Table, Missing, Partition, List, Cached, Changed, Mismatch
};
struct Summary {
    unsigned ref, adsp, aitems, wpss, witems;
};

namespace detail {
constexpr unsigned slots = 3, limit = 64, maxToc = (4096-32)/48;
struct Edge {
    unsigned start, size, pair, entry, end, cached, count, items;
    Status status;
};
struct Pass {
    unsigned count;
    Edge edge[slots];
};
inline bool same(const Edge &a, const Edge &b) {
    return a.start == b.start && a.size == b.size && a.pair == b.pair && a.entry == b.entry &&
           a.end == b.end && a.cached == b.cached && a.count == b.count &&
           a.items == b.items && a.status == b.status;
}

// Validate all boundaries before reading an entry. The only per-entry reads
// are the 3 metadata words. An unscanned suffix never yields Complete.
template<class Read> inline Status scan(const Read &rd, Edge &e, unsigned index) {
    const unsigned start = e.start;
    if (rd(start) != 0x54525024 || rd(start+4) != e.pair || rd(start+8) != e.size)
        return Partition;
    e.end = rd(start+12);
    e.cached = rd(start+16);
    if (e.end < 32 || e.end > e.cached || e.cached > e.size || ((e.end|e.cached) & 3))
        return Partition;
    smem::orderReads();
    // qcom,smem gives AP inbound then AP outbound. Both live and selected
    // DTB identify MPSS=1, ADSP=2, WPSS=13. Item IDs are partition-local.
    const unsigned in = index == 0 ? 435u : (index == 1 ? 443u : 617u);
    const unsigned out = index == 0 ? 428u : (index == 1 ? 429u : 616u);
    for (unsigned at = 32; at < e.end;) {
        const unsigned left = e.end-at;
        if (left < 16 || e.count == limit) return List;
        ++e.count;
        const unsigned word = rd(start+at);
        if ((word & 0xffff) != 0xa5a5) return List;
        const unsigned n = rd(start+at+4), padding = rd(start+at+8);
        const unsigned head = padding >> 16, tail = padding & 0xffff;
        if (((head|n) & 3) || n <= tail ||
            head > left-16 || n > left-16-head) return List;
        const unsigned id = word >> 16;
        const unsigned bit = id == in ? smem::kInbound : id == out ? smem::kOutbound :
            id == 478 ? smem::kDesc : id == 479 ? smem::kTx : id == 480 ? smem::kRx : 0u;
        if (e.items & bit) return List;
        e.items |= bit;
        at += 16+head+n;
    }
    smem::orderReads();
    if (rd(start+12) != e.end || rd(start+16) != e.cached) return Changed;
    return e.cached == e.size ? Complete : Cached;
}

template<class Read> inline void pass(const Read &rd, Pass &p) {
    for (auto &e : p.edge) e.status = Table;
    if (rd(smem::kTable) != 0x434f5424 || rd(smem::kTable+4) != 1) return;
    p.count = rd(smem::kTable+8);
    if (!p.count || p.count > maxToc) return;
    for (auto &e : p.edge) e.status = Missing;
    smem::orderReads();
    for (unsigned i=0; i<p.count; ++i) {
        const unsigned off = smem::kTable+32+i*48, pair = rd(off+12);
        const unsigned host = (pair & 0xffffu) == 0 ? pair >> 16 : pair;
        if (host != 1 && host != 2 && host != 13) continue;
        Edge &e = p.edge[host == 1 ? 0 : host == 2 ? 1 : 2];
        const unsigned start = rd(off), size = rd(off+4);
        if (!start && !size) continue;
        if (e.status != Missing || start < 4096 || start >= smem::kTable ||
            size < 64 || ((start|size) & 7) || size > smem::kTable-start) {
            e.status = Partition;
            continue;
        }
        e.start = start;
        e.size = size;
        e.pair = pair;
        e.entry = off;
        e.status = Complete;
    }
    for (unsigned i=0; i<p.count; ++i) {
        const unsigned off = smem::kTable+32+i*48, start = rd(off), size = rd(off+4);
        for (auto &e : p.edge) {
            if (e.status != Complete) continue;
            if (off == e.entry) {
                if (start != e.start || size != e.size || rd(off+12) != e.pair) e.status = Changed;
            } else if (size && start < e.start+e.size && uint64_t(start)+size > e.start) {
                e.status = Partition;
            }
        }
    }
    for (unsigned i=0; i<slots; ++i) {
        Edge &e = p.edge[i];
        if (e.status == Complete) e.status = scan(rd,e,i);
    }
    smem::orderReads();
    if (rd(smem::kTable+8) != p.count)
        for (auto &e : p.edge) e.status = Changed;
}
} // detail

template<class Read>
inline Summary compare(const Read &rd, const smem::Observation &sample) {
    detail::Pass a{}, b{};
    detail::pass(rd,a);
    smem::orderReads();
    detail::pass(rd,b);
    for (unsigned i=0; i<detail::slots; ++i) {
        auto &e = b.edge[i];
        if (a.count != b.count || !detail::same(a.edge[i],e)) e.status = Changed;
        if (e.status != Complete) e.items = 0;
    }
    auto &m = b.edge[0];
    if (m.status == Complete &&
        (m.items != sample.items || ((sample.result == smem::NoInbound) != !(m.items & smem::kInbound)) ||
         (sample.result != smem::NoInbound &&
         sample.result != smem::Valid && sample.result != smem::BadInbound &&
         sample.result != smem::NoKernel))) m.status = Mismatch;
    return {m.status,b.edge[1].status,b.edge[1].items,b.edge[2].status,b.edge[2].items};
}

inline Summary observe(const volatile uint8_t *bytes, size_t length, const smem::Observation &sample) {
    const uintptr_t start = reinterpret_cast<uintptr_t>(bytes);
    if (!bytes || length != smem::kBytes || (start & 3) || start > ~uintptr_t(0)-length)
        return {Window,Window,0,Window,0};
    return compare(smem::ReadOnly{reinterpret_cast<const volatile uint32_t *>(bytes)},sample);
}
} // peers
} // plrmpss
