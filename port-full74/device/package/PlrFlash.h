// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "Ace6tSmemBus.h"
#include "PlrFlashCore.h"

class PlrFlash {
    Ace6tIoWindow core, mapping, owner, observer, channel;
    unsigned apid = 0;
    bool verified = false;
    bool owned() const;
public:
    bool probe(bool allowWrites);
    bool read(uint8_t reg, uint8_t &value) const;
    bool write(uint8_t reg, uint8_t value) const;
};
