// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "plr.h"
namespace plr {
enum class Request { Accepted, Offline, BadArgument, ReadOnly };

// Use the same I/O and completion contract in the kernel and host tests.
// The caller supplies a sleepable per-volume lock. No lock spans completion.
template<class Lock, class Completion>
Request submit(Lock &lock, const bool &online, plr_disk &disk, bool input, bool output,
               uint64_t sector, uint64_t count, uint64_t capacity, plr_copy copy,
               void *buffer, Completion complete) {
    if (output) return Request::ReadOnly;
    if (!input || !buffer || !copy || !count || !disk.plan) return Request::BadArgument;
    const uint64_t blocks = disk.plan->bytes / PLR_SECTOR;
    if (sector >= blocks || count > blocks - sector || capacity < count * PLR_SECTOR)
        return Request::BadArgument;
    uint64_t actual = 0;
    lock.lock();
    if (!online) { lock.unlock(); return Request::Offline; }
    int status = plr_io(&disk, 0, sector, count, copy, buffer, &actual);
    lock.unlock();
    complete(status == PLR_OK && actual == count * PLR_SECTOR, actual);
    return Request::Accepted;
}

inline bool sameUUID(const plr_disk &disk, const uint8_t uuid[16]) {
    if (!uuid || !disk.plan || !disk.view.hashes ||
        disk.view.image_bytes != disk.plan->bytes) return false;
    for (unsigned i = 0; i < 16; i++)
        if (uuid[i] != disk.view.volume_uuid[i] || uuid[i] != disk.plan->uuid[i]) return false;
    return true;
}
}
