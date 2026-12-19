// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#define IOLog(...) ((void)0)
struct BusModel {
    unsigned version = 0x80000001, apid = 667, count = 700, owner = 0;
    unsigned status = 1, delays = 0, observerCommands = 0, channelCommands = 0;
    unsigned failRead = 0, failWrite = 0, pending = 0, reg = 0, data = 0;
    bool duplicate = false, channelOpened = false;
    uint8_t bytes[256] = {};
    BusModel() { bytes[4] = 0x18; bytes[5] = 7; }
};
extern BusModel model;
inline void IODelay(unsigned n) { assert(n == 1); ++model.delays; }
struct Ace6tIoWindow {
    uint64_t base = 0;
    uint8_t *bytes = nullptr;
    bool open(uint64_t phys, size_t size) {
        if (phys == 0x0c400000) assert(size == 0x3000);
        else if (phys == 0x0c403000 || phys == 0x0c42a000) assert(size == 0x8000);
        else if (phys == 0x0c4c0000 + 0x20 * model.apid) assert(size == 0x20);
        else if (phys == 0x0c900000 + 0x200 * model.apid) {
            assert(size == 0x200);
            model.channelOpened = true;
        } else assert(false);
        base = phys;
        bytes = model.bytes;
        return true;
    }
    uint32_t read(uint32_t offset) const {
        assert(bytes);
        if (base == 0x0c400000) return offset ? model.count : model.version;
        if (base == 0x0c403000)
            return offset == model.apid * 4 || (model.duplicate && !offset) ? 0x1ee : 0;
        if (base == 0x0c42a000) return model.owner;
        if (offset == 8) return model.pending;
        assert(offset == 0x18 && base == 0x0c4c0000 + 0x20 * model.apid);
        return bytes[model.reg];
    }
    void write(uint32_t offset, uint32_t value) const {
        assert(bytes);
        if (base == 0x0c4c0000 + 0x20 * model.apid) {
            assert(offset == 0 && (value & (1u<<27)) && !(value & 0xf));
            model.reg = (value >> 4) & 255;
            model.pending = ++model.observerCommands == model.failRead ? 4 : model.status;
        } else {
            assert(base == 0x0c900000 + 0x200 * model.apid);
            if (offset == 0x10) { model.data = value; return; }
            assert(offset == 0 && !(value & ~0xff0u));
            model.reg = value >> 4;
            switch (model.reg) {
                case 0x3e: case 0x41: case 0x42: case 0x45:
                case 0x46: case 0x49: case 0x4a: case 0x4d: case 0x4e: case 0xed: break;
                default: assert(false);
            }
            model.pending = ++model.channelCommands == model.failWrite ? 4 : model.status;
            if (model.pending == 1) bytes[model.reg] = model.data;
        }
    }
};
