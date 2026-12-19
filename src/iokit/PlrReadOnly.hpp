// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <IOKit/IOService.h>
#include "plr.h"
// A board provider must supply immutable, checked, disjoint mappings. Holding
// pinOwner MUST keep every mapping alive. This interface takes no physical
// addresses, paths, boot arguments, or device tree pointers.
IOReturn plr_publish_pair(IOService *parent, OSObject *pinOwner,
                          const plr_input *os, const plr_input *system);
bool plr_provider_matches(IOService *provider, const uint8_t uuid[16]);
