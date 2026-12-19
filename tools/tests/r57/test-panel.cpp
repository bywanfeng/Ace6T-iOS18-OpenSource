// SPDX-License-Identifier: BSD-2-Clause-Patent
// In-memory command engine. Never maps a hardware address.
#include "PlrPanelDbv.hpp"
#include <cassert>
#include <cstdio>
#include <array>

struct Window {
    std::array<uint32_t,256> regs{};
    unsigned delays = 0, triggers = 0, writes = 0;
    unsigned commands[2]{}, words = 0;
    bool done = true, inflight = false;
    uint32_t read(unsigned offset) const {
        assert(offset % 4 == 0 && offset / 4 < regs.size());
        return regs[offset/4];
    }
    void write(unsigned offset, unsigned value) {
        ++writes;
        assert(offset != 0x1ec);
        if (offset == 0x17c) {
            assert(words < 2);
            commands[words++] = value;
        } else if (offset == 0x90) {
            assert(words == 2 && value == 1);
            ++triggers;
            regs[0x110/4] |= done;
            if (inflight) regs[8/4] |= 2;
        } else if (offset == 0x110) {
            regs[offset/4] = value & ~1u; // W1C DMA completion
        } else {
            regs[offset/4] = value;
        }
    }
};
int main() {
    using namespace plrpanel;
    for (unsigned level = 0; level <= MaxDbv+1; ++level) {
        Window d{}, clock{};
        clock.regs[0] = 0x2a1;
        d.regs[0] = 0x100;
        d.regs[1] = 5;
        d.regs[0x3c/4] = 0x44000000;
        d.regs[0x390/4] = 2;
        d.regs[0x84/4] = 9;
        d.regs[0x100/4] = 1;
        d.regs[0x104/4] = 3;
        const auto before = d.regs;
        const auto rc = brightness(d,clock,level,[](unsigned){assert(false);});
        if (!level || level>MaxDbv) {
            assert(rc==NoLink && !d.writes && !clock.writes);
        } else {
            assert(rc==Done && d.triggers==1 && d.words==2);
            assert(d.commands[0]==0xc0390003 && (d.commands[1]&0xff0000ff)==0xff000051);
            assert((((d.commands[1]>>8)&255)*256+((d.commands[1]>>16)&255))==level);
        }
        assert(d.regs == before && clock.regs[0]==0x2a1);
    }
    for(unsigned n=0;n<5;n++){
        Window d{}, clock{};
        d.regs[0]=1;
        d.regs[1]=n==0 ? 0 : 5;
        if(n==1) d.regs[2]=6;
        if(n==2) d.regs[0x15c/4]=1;
        d.done=false;
        d.inflight=n==4;
        const auto before = d.regs;
        const auto rc = brightness(d,clock,99,[&](unsigned us){assert(us==25); ++d.delays;});
        assert(rc==(n==0 ? NoLink : n<3 ? Busy : n==3 ? TimedOut : InFlight));
        assert(d.triggers==(n>=3) && d.delays==((n==1 || n>=3) ? 800u : 0u));
        if (n!=4) assert(d.regs==before);
    }
    puts("PASS panel 3515 brightness levels, two invalid values, five failure paths");
}
