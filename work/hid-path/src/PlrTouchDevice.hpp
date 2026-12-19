// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <IOKit/IOService.h>
#include "TouchRoute.hpp"
// No automatic publishing. The board provider owns init, attach and start.
IOService *plr_touch_allocate(const plrtouch::Layout &);
bool plr_touch_publish_display(IOService *);
bool plr_touch_snapshot(IOService *,plrtouch::Stats *);
extern "C" bool ace6t_publish_physical_touch(unsigned,const uint16_t *,const uint16_t *,const uint8_t *);
