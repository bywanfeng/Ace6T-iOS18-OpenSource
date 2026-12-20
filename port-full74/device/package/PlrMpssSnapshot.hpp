// SPDX-License-Identifier: BSD-2-Clause-Patent
// PLR110. Inspect only metadata in the AP's existing SMEM mapping. No cached
// item payload, GLINK FIFO, free area, crash reason, or private NV is consumed.
#pragma once
#include <stdint.h>
#include <stddef.h>

namespace plrmpss {
namespace smem {
enum Result : unsigned {
    Valid = 0, BadWindow, BadTable, NoPartition, BadPartition, BadList,
    NoInbound, BadInbound, NoKernel, Changed, CachedNotScanned
};
struct Observation {
    Result result;
    unsigned items, state, restart;
};
constexpr unsigned kBytes = 0x200000, kTable = kBytes - 4096;
constexpr unsigned kOutbound = 1, kInbound = 2, kDesc = 4, kTx = 8, kRx = 16;
struct ReadOnly {
    const volatile uint32_t *base;
    uint32_t operator()(unsigned offset) const { return base[offset >> 2]; }
};
static inline void orderReads() {
#if defined(__aarch64__)
    __asm__ volatile("dmb oshld" ::: "memory");
#else
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
#endif
}

// Local copies of all untrusted sizes are checked before every derived read.
// The generic SMEM peer API can allocate and acknowledge restarts. This path
// needs neither operation and cannot safely assume its locks are held.
template<class Read>
inline Observation once(const Read &rd) {
    if (rd(kTable) != 0x434f5424 || rd(kTable + 4) != 1) return {BadTable, 0, 0, 0};
    const unsigned count = rd(kTable + 8);
    if (count > (4096 - 32) / 48) return {BadTable, 0, 0, 0};
    unsigned start = 0, size = 0, peers = 0;
    for (unsigned i = 0; i < count; ++i) {
        const unsigned at = kTable + 32 + i * 48, pair = rd(at + 12);
        if (pair != 1 && pair != 0x10000) continue; // AP=0, MPSS=1
        const unsigned p = rd(at), n = rd(at + 4);
        if (!p && !n) continue;
        if (start || !p || (p & 7) || (n & 7) || p >= kTable || n < 64 || n > kTable - p)
            return {BadPartition, 0, 0, 0};
        start = p; size = n; peers = pair;
    }
    if (!start) return {NoPartition, 0, 0, 0};
    for (unsigned i = 0; i < count; ++i) {
        const unsigned at = kTable + 32 + i * 48, p = rd(at), n = rd(at + 4);
        if (!n || (p == start && n == size && rd(at + 12) == peers)) continue;
        if (p < start + size && uint64_t(p) + n > start) return {BadPartition, 0, 0, 0};
    }
    if (rd(start) != 0x54525024 || rd(start + 4) != peers || rd(start + 8) != size)
        return {BadPartition, 0, 0, 0};
    const unsigned end = rd(start + 12), cached = rd(start + 16);
    if (end < 32 || end > cached || cached > size || ((end | cached) & 3))
        return {BadPartition, 0, 0, 0};
    orderReads();
    unsigned inbound = 0, bytes = 0, items = 0, seen = 0;
    for (unsigned at = 32; at < end;) {
        if (++seen > 512 || end - at < 16) return {BadList, 0, 0, 0};
        const unsigned word = rd(start + at), n = rd(start + at + 4), pad = rd(start + at + 8);
        const unsigned head = pad >> 16, tail = pad & 0xffff;
        if ((word & 0xffff) != 0xa5a5 || ((head | n) & 3) || n <= tail ||
            head > end - at - 16 || n > end - at - 16 - head) return {BadList, 0, 0, 0};
        at += 16 + head;
        unsigned bit = 0;
        switch (word >> 16) {
            // qcom,smem on alor is ordered INBOUND, OUTBOUND (AP view).
            case 428: bit = kOutbound; break;
            case 435: bit = kInbound; inbound = start + at; bytes = n - tail; break;
            case 478: bit = kDesc; break;
            case 479: bit = kTx; break;
            case 480: bit = kRx; break;
            default: break;
        }
        if (items & bit) return {BadList, 0, 0, 0};
        items |= bit;
        at += n;
    }
    if (!inbound) return {cached < size ? CachedNotScanned : NoInbound, items, 0, 0};
    if (bytes < 20 || rd(inbound) != 0x504d5324 || (rd(inbound + 4) & 255) != 1 ||
        rd(inbound + 8) != 1) return {BadInbound, items, 0, 0};
    const unsigned counts = rd(inbound + 12), capacity = counts & 0xffff, valid = counts >> 16;
    if (!capacity || capacity > 16 || valid > capacity || 20 + 20 * capacity > bytes)
        return {BadInbound, items, 0, 0};
    const unsigned restart = rd(inbound + 16) & 1;
    unsigned found = 0, state = 0;
    for (unsigned i = 0; i < valid; ++i) {
        const unsigned off = inbound + 20 + i * 20;
        // "slave-kernel\0". Never read a value from a different named entry.
        if (rd(off) != 0x76616c73 || rd(off + 4) != 0x656b2d65 ||
            rd(off + 8) != 0x6c656e72 || (rd(off + 12) & 255)) continue;
        if (++found > 1) return {BadInbound, items, 0, 0};
        state = rd(off + 16) & 0x8f; // fatal, ready, handover, stop-ack, shutdown-ack
    }
    orderReads();
    if (rd(start + 12) != end || rd(start + 16) != cached || rd(inbound + 12) != counts)
        return {Changed, 0, 0, 0};
    return {found ? Valid : NoKernel, items, state, found ? restart : 0};
}

template<class Read>
inline Observation stable(const Read &rd) {
    const auto a = once(rd);
    orderReads();
    const auto b = once(rd);
    if (a.result != b.result || a.items != b.items || a.state != b.state || a.restart != b.restart)
        return {Changed, 0, 0, 0};
    return b;
}
inline Observation snapshot(const volatile uint8_t *bytes, size_t length) {
    if (!bytes || length != kBytes || (reinterpret_cast<uintptr_t>(bytes) & 3))
        return {BadWindow, 0, 0, 0};
    return stable(ReadOnly{reinterpret_cast<const volatile uint32_t *>(bytes)});
}
} // namespace smem
} // namespace plrmpss
