// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <IOKit/IOService.h>
#include "TouchRoute.hpp"

struct PlrEdgeDiag {
    uint32_t installStatus; // 0=not run, 1=other class, 2=slot check failed, 3=installed
    uint32_t copiedSlots;
    uint32_t badSlot;
    uint32_t dispatchCalls;
    uint32_t begun;
    uint32_t edgeHits;
    uint32_t skipped;
    uint32_t lastIdx;
    int32_t lastX;
    int32_t lastY;
    uint32_t lastMask;
    uint32_t lastEdge;
};

class IOWorkLoop;
IOService *plr_touch_allocate(const plrtouch::Layout &);
IOService *plr_button_allocate(void);
bool plr_touch_publish_display(IOService *);
// True means the workloop accepted the input. 'accepted' distinguishes an
// actual successful HID submission from an unchanged sensor sample.
bool plr_touch_publish_contacts(const plrtouch::Contacts &,bool &accepted);
bool plr_touch_snapshot(IOService *, plrtouch::Stats *);
void plr_touch_edge_diag(PlrEdgeDiag *);
void ace6t_buttons_start(OSObject *owner, IOWorkLoop *loop, void (*sink)(void *, uint32_t));
void ace6t_buttons_stop(IOWorkLoop *loop);
extern "C" bool ace6t_publish_physical_touch(unsigned, const uint16_t *, const uint16_t *, const uint8_t *);
