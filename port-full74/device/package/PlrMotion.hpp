// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "Adsp/QcomGlink.h"
#include "PlrMotionProtocol.hpp"

void plr_motion_open(QcomGlink *);
bool plr_motion_opened();
bool plr_motion_poll(bool streams);
void plr_motion_finish();
void plr_motion_submit(unsigned sensor, const plrmotion::Sample &sample);
void plr_motion_stop_hid();
