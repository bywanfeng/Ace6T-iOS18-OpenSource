// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "Ace6tA829Buffers.h"
#include "Ace6tA829ContextQueue.h"
// Serialized, synchronous HWSCHED submission with persistent 12-slot context
// reuse and incremental SMMU page-table updates. A lost context retains its
// BOs until reset.
extern "C" IOReturn ace6t_a829_runtime_submit(Ace6tA829Buffers *,
    const Ace6tA829Ib *, unsigned, bool *lost);
extern "C" bool ace6t_a829_runtime_ready(void);
extern "C" void ace6t_a829_runtime_note(uint32_t, uint32_t);
extern "C" IOReturn ace6t_a829_runtime_timestamp(uint64_t *ticks);
extern "C" void ace6t_a829_runtime_error_text(uint32_t wordOffset, const uint32_t *words, uint32_t count);
// Development snapshot for automatic fault collection through memory type 0x8290.
extern "C" IOMemoryDescriptor *ace6t_a829_runtime_snapshot(void);
