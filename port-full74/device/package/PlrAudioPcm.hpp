// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "Ace6tAudioAbi.h"

// Device format from the PLR110 speaker shmem endpoint, packed signed Q23.
// Keep the HAL ABI unchanged. Only the owner calls these under controlLock.
namespace plraudio {
constexpr unsigned kSlots = 3, kSlotBytes = 4096;
constexpr unsigned kPeriod = ACE6T_AUDIO_PERIOD_FRAMES;
constexpr unsigned kPeriodBytes = kPeriod * ACE6T_AUDIO_CHANNELS * 3;
constexpr unsigned kRing = ACE6T_AUDIO_RING_FRAMES;
static_assert(ACE6T_AUDIO_RATE == 48000 && ACE6T_AUDIO_CHANNELS == 2 &&
              kPeriod == 480 && kPeriodBytes <= kSlotBytes && kRing >= kSlots * kPeriod);

struct Receipt {
    uint32_t epoch;
    uint64_t frame;
};

class Output {
    unsigned issued = 0;
    static bool active(const Ace6tAudioControl &c) {
        return __atomic_load_n(&c.state, __ATOMIC_ACQUIRE) == (Ace6tAudioReady | Ace6tAudioRunning);
    }
public:
    void reset() { issued = 0; }

    // A null destination only checks availability for prebuffering.
    bool stage(const Ace6tAudioControl &c, const Ace6tAudioRing &r, unsigned ahead,
               uint8_t *dst, unsigned capacity, Receipt &ticket) {
        ticket = {};
        if (ahead >= kSlots || (dst && capacity < kPeriodBytes) || !active(c)) return false;
        const auto epoch = __atomic_load_n(&c.out_seq, __ATOMIC_ACQUIRE);
        const auto first = __atomic_load_n(&c.out_frames, __ATOMIC_RELAXED);
        const auto last = __atomic_load_n(&r.produced, __ATOMIC_ACQUIRE);
        if (!epoch || (epoch & 1u) || last < first || last - first > kRing ||
            last - first < (ahead + 1u) * kPeriod) return false;
        const uint64_t start = first + ahead * kPeriod;
        if (dst) {
            if (issued & (1u << ahead)) return false;
            for (unsigned i = 0; i < kPeriod; ++i) {
                const auto at = ((start + i) % kRing) * ACE6T_AUDIO_CHANNELS;
                for (unsigned ch = 0; ch < ACE6T_AUDIO_CHANNELS; ++ch) {
                    // S16 -> packed Q23 at unity gain. Shifting a negative
                    // signed sample is undefined in pre-C++20 modes.
                    const uint16_t raw = static_cast<uint16_t>(r.samples[at + ch]);
                    *dst++ = 0;
                    *dst++ = static_cast<uint8_t>(raw);
                    *dst++ = static_cast<uint8_t>(raw >> 8);
                }
            }
            issued |= 1u << ahead;
        }
        ticket = {epoch, start};
        return true;
    }

    // Advance only on the in-order acknowledgement of this period. A late
    // callback from a stopped owner cannot retire data from its successor.
    bool complete(Ace6tAudioControl &c, Receipt ticket) {
        if (!(issued & 1u) || !active(c) || ticket.epoch != c.out_seq ||
            ticket.frame != c.out_frames) return false;
        issued >>= 1;
        __atomic_store_n(&c.out_frames, ticket.frame + kPeriod, __ATOMIC_RELEASE);
        return true;
    }
};
}
