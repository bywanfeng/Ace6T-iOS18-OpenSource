// SPDX-License-Identifier: BSD-2-Clause-Patent
// Reuse the exact R64 Proof callbacks for both builds. With R65, define
// PLR_DMA_BASELINE and compile against the archived R65 grant consumer.
int main() {
    surveys(false);
    surveys(true);
    grants();
    Proof f{};
    auto b=f.binding();
#ifndef PLR_DMA_BASELINE
    const auto saved=f.l;
    b.reservation=&saved;
    b.grant.generation=b.generation;
#endif
    f.run(&b,true);
    const auto base=plrAudioRpcBase(&f.l);
    // Same rounded RPC address, heap, boot key, epoch. A different physical
    // reservation must not inherit the grant even with a consistent CRC.
    ++f.l.rawCount;
    ++f.l.finalCount;
    f.l.pool+=page;
    f.l.crc=plrAudioCrc(&f.l);
    assert(valid(f.l) && base==plrAudioRpcBase(&f.l));
#ifdef PLR_DMA_BASELINE
    f.run(&b,true);
    puts("R65 RAM reproduction, changed reservation accepted");
#else
    f.run(&b,false);
    assert(f.pages==0);
    puts("PASS current RAM grant, changed reservation rejected before first translation");
#endif
}
