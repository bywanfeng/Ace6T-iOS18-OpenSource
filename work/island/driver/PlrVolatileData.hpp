// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <IOKit/IOService.h>
#include "PlrVolatileInput.hpp"

// The pin owner must retain the input memory throughout this service's life.
// No boot arguments, device tree, paths, physical addresses or backing store.
IOReturn plr_publish_volatile_data(IOService *parent, OSObject *pin,
                                   const plr_volatile_input *input);
bool plr_volatile_data_matches(IOService *provider, const uint8_t uuid[16]);
bool plr_volatile_data_stats(IOService *provider, plr_volatile_stats *stats);
