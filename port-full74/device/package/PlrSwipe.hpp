// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <stdint.h>

namespace plrdisplay {
struct HidMark {
    uint64_t ticks;
    unsigned sequence, phase;
    uint64_t firstTicks, firstTag, moveTicks;
    HidMark earliestAfter(uint64_t base) const {
        if (ticks <= base) return {};
        if (firstTicks > base && firstTicks <= ticks)
            return {firstTicks, unsigned(firstTag >> 2), unsigned(firstTag & 3), 0, 0, moveTicks};
        return *this;
    }
};

// Single touch-workloop producer. A bounded search at swap validation
// excludes contacts delivered during the copy or while the swap retired.
// The double read of each tag rejects overwritten slots without spinning.
struct HidHistory {
    static constexpr unsigned capacity = 128;
    struct Slot { uint64_t tag, ticks, firstTicks, firstTag, moveTicks; unsigned contact; } slots[capacity]{};
    unsigned published = 0, down = 0;
    uint64_t firstTicks = 0, firstTag = 0, moveTicks = 0; // producer only

    void push(uint64_t ticks, unsigned phase, uint64_t lastRetire = 0) {
        if (!ticks || !phase || phase > 3) return;
        unsigned seq = __atomic_load_n(&published, __ATOMIC_RELAXED) + 1;
        if (!seq) seq = 1;
        auto &slot = slots[seq % capacity];
        const uint64_t tag = (uint64_t(seq) << 2) | phase;
        // Retain the earliest still-pending input even during a freeze that
        // spans more than one ring. Repeated moves must not reset its age.
        if (firstTicks <= lastRetire) {
            firstTicks = ticks;
            firstTag = tag;
        }
        if (phase == 2) moveTicks = ticks;
        if (phase == 1) down = seq;
        if (phase == 3) down = 0;
        __atomic_store_n(&slot.tag, 0, __ATOMIC_SEQ_CST);
        __atomic_store_n(&slot.ticks, ticks, __ATOMIC_SEQ_CST);
        __atomic_store_n(&slot.firstTicks, firstTicks, __ATOMIC_SEQ_CST);
        __atomic_store_n(&slot.firstTag, firstTag, __ATOMIC_SEQ_CST);
        __atomic_store_n(&slot.moveTicks, moveTicks, __ATOMIC_SEQ_CST);
        __atomic_store_n(&slot.contact, down, __ATOMIC_SEQ_CST);
        __atomic_store_n(&slot.tag, tag, __ATOMIC_SEQ_CST);
        __atomic_store_n(&published, seq, __ATOMIC_RELEASE);
    }

    HidMark before(uint64_t cutoff, unsigned *contact = nullptr) const {
        if (contact) *contact = 0;
        unsigned seq = __atomic_load_n(&published, __ATOMIC_ACQUIRE);
        for (unsigned i = 0; seq && i < capacity; ++i, --seq) {
            const auto &slot = slots[seq % capacity];
            auto tag = __atomic_load_n(&slot.tag, __ATOMIC_SEQ_CST);
            if ((tag >> 2) != seq) return {};
            auto time = __atomic_load_n(&slot.ticks, __ATOMIC_SEQ_CST);
            if (time <= cutoff) {
                HidMark mark{time, seq, unsigned(tag & 3u),
                             __atomic_load_n(&slot.firstTicks, __ATOMIC_SEQ_CST),
                             __atomic_load_n(&slot.firstTag, __ATOMIC_SEQ_CST),
                             __atomic_load_n(&slot.moveTicks, __ATOMIC_SEQ_CST)};
                unsigned owner = contact ? __atomic_load_n(&slot.contact, __ATOMIC_SEQ_CST) : 0;
                if (tag != __atomic_load_n(&slot.tag, __ATOMIC_SEQ_CST)) return {};
                if (contact) *contact = owner;
                return mark;
            }
            if (tag != __atomic_load_n(&slot.tag, __ATOMIC_SEQ_CST)) return {};
        }
        return {};
    }
};

struct GapEvent {
    uint64_t input, retire, gap, age;
    unsigned frame, sequence, kind, phase;
};
struct GapBins {
    unsigned bins[8]{};
    uint64_t peak = 0;
    unsigned total() const {
        unsigned count = 0;
        for (unsigned n : bins) count += n;
        return count;
    }
};
struct GapTotals {
    // One writer, independent periodic reader. Reads retry at the next poll
    // on contention. No workloop, lock or I/O on the HID producer.
    unsigned revision = 0, frame = 0;
    uint64_t ticks = 0;
    GapBins totals[3]{};
    uint64_t lastLog[3]{};
    uint64_t latest() const { return __atomic_load_n(&ticks, __ATOMIC_SEQ_CST); }
    static unsigned bin(uint64_t us) {
        return us < 16667 ? 0 : us < 33334 ? 1 : us < 50000 ? 2 : us < 100000 ? 3 :
               us < 500000 ? 4 : us < 1000000 ? 5 : us < 5000000 ? 6 : 7;
    }
    bool record(unsigned f, uint64_t nowTicks, uint64_t now, uint64_t previous,
                const HidMark &first, uint64_t input, GapEvent &event) {
        const uint64_t before = latest();
        if (!f || nowTicks <= before || now < previous) return false;
        const unsigned prior = __atomic_load_n(&frame, __ATOMIC_SEQ_CST);
        __atomic_add_fetch(&revision, 1u, __ATOMIC_SEQ_CST);
        __atomic_store_n(&ticks, nowTicks, __ATOMIC_SEQ_CST);
        __atomic_store_n(&frame, f, __ATOMIC_SEQ_CST);
        bool emit = false;
        if (prior && f == prior + 1u) {
            const uint64_t gap = now - previous;
            const unsigned kind = !first.sequence ? 0 : first.moveTicks > before ? 2 : 1;
            auto &series = totals[kind];
            __atomic_add_fetch(&series.bins[bin(gap)], 1u, __ATOMIC_SEQ_CST);
            if (gap > __atomic_load_n(&series.peak, __ATOMIC_SEQ_CST))
                __atomic_store_n(&series.peak, gap, __ATOMIC_SEQ_CST);
            if (gap >= 100000 && (!lastLog[kind] || now - lastLog[kind] >= 1000000)) {
                lastLog[kind] = now;
                event = {input, now, gap, first.sequence && input <= now ? now-input : 0,
                         f, first.sequence, kind, first.phase};
                emit = true;
            }
        }
        __atomic_add_fetch(&revision, 1u, __ATOMIC_SEQ_CST);
        return emit;
    }
    bool snapshot(unsigned &f, uint64_t &tick, GapBins *out) const {
        const unsigned version = __atomic_load_n(&revision, __ATOMIC_SEQ_CST);
        if (version & 1u) return false;
        f = __atomic_load_n(&frame, __ATOMIC_SEQ_CST);
        tick = latest();
        if (out) for (unsigned k = 0; k < 3; ++k) {
            for (unsigned i = 0; i < 8; ++i)
                out[k].bins[i] = __atomic_load_n(&totals[k].bins[i], __ATOMIC_SEQ_CST);
            out[k].peak = __atomic_load_n(&totals[k].peak, __ATOMIC_SEQ_CST);
        }
        return version == __atomic_load_n(&revision, __ATOMIC_SEQ_CST);
    }
};

struct GapPoll {
    uint64_t logged = 0, sampled = 0;
    unsigned sample = 0, lastFrame = 0, lastSequence = 0;
    bool pending(unsigned f, uint64_t previous, const HidMark &first, uint64_t input,
                 uint64_t now, GapEvent &event) {
        if (!first.sequence || !input || now < input || input < previous || now - input < 100000)
            return false;
        const uint64_t interval = lastSequence == first.sequence && logged >= input &&
                                  logged - input >= 5000000 ? 30000000 : 1000000;
        if (logged && (now <= logged || now - logged < interval)) return false;
        logged = now;
        lastSequence = first.sequence;
        event = {input, previous, previous ? now-previous : 0, now-input, f, first.sequence, 3, first.phase};
        return true;
    }
    bool due(uint64_t now) const { return !sample || (now > sampled && now-sampled >= 15000000); }
    bool publish(unsigned f, uint64_t now) {
        if (!due(now) || f < 2 || lastFrame == f) return false;
        sampled = now;
        lastFrame = f;
        ++sample;
        return true;
    }
};

struct SwipeFrame {
    // All times below are mach_absolute_time converted to microseconds.
    uint64_t hid, valid, start, post, retire;
    unsigned attempt, frame, sequence, phase;
};

// Never attribute another writer's post to the caller. A successful,
// synchronous CPU transfer has to advance posted exactly once. Exclude
// blank transfers and failed retirements at the call site as well.
struct PostedFrame {
    unsigned attempt = 0, frame = 0;
    uint64_t start = 0, post = 0;
    void save(unsigned n, unsigned f, uint64_t begin, uint64_t end) {
        __atomic_store_n(&frame, 0, __ATOMIC_SEQ_CST);
        __atomic_store_n(&attempt, n, __ATOMIC_SEQ_CST);
        __atomic_store_n(&start, begin, __ATOMIC_SEQ_CST);
        __atomic_store_n(&post, end, __ATOMIC_SEQ_CST);
        __atomic_store_n(&frame, f, __ATOMIC_SEQ_CST);
    }
    bool match(unsigned previous, uint64_t valid, uint64_t confirmed, uint64_t retired, SwipeFrame &out) const {
        unsigned f = __atomic_load_n(&frame, __ATOMIC_SEQ_CST);
        if (!f || f != previous + 1u || !valid) return false;
        out.attempt = __atomic_load_n(&attempt, __ATOMIC_SEQ_CST);
        out.frame = f;
        out.start = __atomic_load_n(&start, __ATOMIC_SEQ_CST);
        out.post = __atomic_load_n(&post, __ATOMIC_SEQ_CST);
        out.valid = valid;
        out.retire = retired;
        return f == __atomic_load_n(&frame, __ATOMIC_SEQ_CST) &&
               valid <= out.start && out.start <= out.post && out.post <= confirmed && confirmed <= retired;
    }
};

struct SwipeSample { SwipeFrame row; unsigned mode; };
struct SwipeWindow {
    SwipeFrame older{}, last{};
    unsigned tail = 0;
    uint64_t lastSlow = 0, lastNormal = 0;
    unsigned push(SwipeFrame now, SwipeSample (&out)[3]) {
        if (!now.frame || !now.valid || now.valid > now.start || now.start > now.post ||
            now.post > now.retire || now.retire < last.retire) return 0;
        const bool adjacent = last.frame && last.frame + 1u == now.frame;
        const bool arrived = adjacent && now.hid > last.retire && now.hid <= now.valid;
        if (!now.sequence || !now.hid || now.hid > now.valid || (!arrived && now.valid - now.hid > 500000)) {
            now.hid = 0;
            now.sequence = now.phase = 0;
        }
        if (!adjacent) {
            older = last = {};
            tail = 0;
        }
        const bool gap = (arrived || last.sequence) && now.sequence != last.sequence && now.retire - last.retire >= 33334;
        const bool slow = now.sequence && (now.post - now.start >= 16667 ||
                                           now.retire - now.valid >= 33334 || gap);
        const bool longStall = slow && adjacent && now.retire - last.retire >= 1000000;
        unsigned count = 0;
        if (tail && !longStall) {
            out[count++] = {now, 3};
            --tail;
        } else if (slow && (longStall || !lastSlow || now.retire - lastSlow >= 10000000)) {
            if (older.frame) out[count++] = {older, 1};
            if (last.frame) out[count++] = {last, 1};
            out[count++] = {now, 2};
            tail = 2;
            lastSlow = lastNormal = now.retire;
        } else if (now.sequence && now.sequence != last.sequence &&
                   (!lastNormal || now.retire - lastNormal >= 2000000)) {
            // Sparse non-trigger control, which may itself be slow.
            out[count++] = {now, 0};
            lastNormal = now.retire;
        }
        older = last;
        last = now;
        return count;
    }
};
} // namespace plrdisplay
