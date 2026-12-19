// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "PlrFlash.h"
BusModel model;
static void off_verified() {
    assert(!(model.bytes[0x4e] & 0x09));
    assert(!(model.bytes[0x46] & 0x80));
    assert(!(model.bytes[0x4a] & 0x7f));
    assert(!(model.bytes[0x4d] & 0x7f));
}
int main() {
    using namespace PlrTorch;
    for (int n = 0; n <= 12; ++n) {
        model = {};
        bool opt = n != 0;
        switch(n) {
            case 1: model.version = 0x70000000; break;
            case 2: model.owner = 3; break;
            case 3: model.duplicate = true; break;
            case 4: model.apid = 1024; model.count = 1100; break;
            case 5: model.bytes[4] = 0x10; break;
            case 6: model.bytes[5] = 0x04; break;
            case 7: model.bytes[6] = 1; break;
            case 8: model.bytes[7] = 0x20; break;
            case 9: model.bytes[9] = 8; break;
            case 10: model.bytes[0x4e] = 2; break;
            case 11: model.status = 0; break;
            case 12: model.status = 5; break;
        }
        PlrFlash d;
        assert(!d.probe(opt));
        assert(!d.write(0x46, 0x80) && !model.channelOpened && !model.channelCommands);
        if (n == 11) assert(model.delays == 1000);
        if (n == 0) assert(model.observerCommands == 7);
    }
    unsigned reads = 0, writes = 0;
    for (unsigned ma = 0; ma <= 320; ++ma) {
        model = {};
        model.bytes[0x49] = 0x66;
        PlrFlash d;
        assert(d.probe(true) && !model.channelCommands);
        if (!ma || ma > 300 || ma % 10) {
            assert(!on(d, ma) && !model.channelCommands);
            continue;
        }
        assert(on(d, ma));
        assert(model.bytes[0x4e] == 9 && model.bytes[0x46] == 128);
        assert(model.bytes[0x49] == 0x6f && model.bytes[0xed] == 29);
        assert(model.bytes[0x3e] == 0xe3 && model.bytes[0x41] == 0xe3);
        assert(model.bytes[0x42] == ma/10 - 1 && model.bytes[0x45] == ma/10 - 1);
        assert(model.bytes[0x4a] == 1 && model.bytes[0x4d] == 1);
        reads = model.observerCommands;
        writes = model.channelCommands;
        assert(off(d));
        off_verified();
    }
    for (unsigned i = 1; i <= writes; ++i) {
        model = {};
        PlrFlash d;
        assert(d.probe(true));
        model.failWrite = i;
        assert(!on(d, 300));
        off_verified();
    }
    for (unsigned i = 8; i <= reads; ++i) {
        model = {};
        PlrFlash d;
        assert(d.probe(true));
        model.failRead = i;
        assert(!on(d, 300));
        off_verified();
    }
    model = {};
    PlrFlash d;
    assert(d.probe(true));
    model.owner = 1;
    assert(!on(d, 300) && !model.channelCommands);
    model.owner = 0;
    model.bytes[7] = 4;
    assert(!on(d, 300) && !model.channelCommands);
    printf("PASS PLR torch 13 probe blocks, 321 current inputs, %u write faults, %u read faults, ownership loss and runtime fault\n", writes, reads - 7);
}
