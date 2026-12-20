# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Single-owner PLR110 join queues. Leave all authentication decisions upstream."""


def adapt(text):
    def change(old, new):
        nonlocal text
        if text.count(old) != 1:
            raise ValueError('unexpected PLR110 join source at ' + old.splitlines()[0])
        text = text.replace(old, new, 1)

    # receiveEthernet recycles every descriptor in a batch, even after its
    # callback returns true. A slot taken by a previous phase otherwise hides
    # the expected message when both arrive before the next 20 ms poll.
    # Reuse the same structural predicates inside the batch. Keep the outer
    # checks and the complete original integrity verification in the caller.
    def predicate(start):
        at = text.index('if (' + start) + 4
        cond = text[at:text.index(') {', at)]
        if text.count(cond) != 1:
            raise ValueError('ambiguous join predicate')
        return cond

    initial = predicate('first.length && first.info()')
    reply = predicate('third.length && (third.info()')
    if 'first.bytes' not in reply or 'third.bytes' not in reply:
        raise ValueError('unexpected station message matching')
    signature = '    void sampleReo(const uint8_t *mac, const uint8_t *bssid, EapolKey &key) {'
    change(signature, '''    // Per-attempt counters only. The single WPSS worker still owns the buffers.
    void sampleReo(const uint8_t *mac, const uint8_t *bssid, EapolKey &key,
                   const EapolKey *prior, unsigned &skipped) {''')
    copied = '            memcpy(key.bytes, payload, bytes);'
    change(copied, copied + '''
            const auto &first = prior ? *prior : key;
            const auto &third = key;
            const bool expected = prior ? (''' + reply + ''') : (''' + initial + ''');
            if (!expected) {
                key.length = 0;
                ++skipped;
                return false;
            }''')
    change('    auto join = [&]() {', '''    unsigned skippedFirst = 0, skippedThird = 0, txBusy = 0, txReturns = 0;
    auto join = [&]() {''')
    for name, arguments in (('first', 'nullptr, skippedFirst'), ('third', '&first, skippedThird')):
        before='htc.sampleReo(mac, bss.bssid, ' + name + ');'
        change(before, before[:-2]+', '+arguments+');')
    # A busy ring is a failed send, not an acknowledged frame. Cleanup
    # follows the same paths as the existing send/timeout errors.
    send2='            htc.sendEapol(mac, bss.bssid, second, stationM2 != 0);'
    send4='            htc.sendEapol(mac, bss.bssid, fourth, stationM2 == 2, true);'
    change('    void sendEapol(', '    bool sendEapol(')
    change('''        if (m4) m4Cookie = txHead / 8 + 1;
        sendEthernet(frame, sizeof(frame), !station, 6);''', '''        // A late completion can outlive its association. Select a free DMA
        // buffer independently of the descriptor and retain WBM headroom.
        drainTxReturns();
        const unsigned slot = plrDataSlot(readTclTail());
        if (slot >= kTxEntries) return false;
        if (m4) m4Cookie = slot + 1;
        sendEthernet(frame, sizeof(frame), !station, 6, true, slot);
        return true;''')
    change(send2, '''            if (!htc.sendEapol(mac, bss.bssid, second, stationM2 != 0)) {
                txBusy = 2;
                return EAGAIN;
            }''')
    change(send4, '''            if (!htc.sendEapol(mac, bss.bssid, fourth, stationM2 == 2, true)) {
                txBusy = 4;
                cc_clear(sizeof(gtk), gtk);
                return EAGAIN;
            }''')
    third='                htc.sampleReo(mac, bss.bssid, third, &first, skippedThird);'
    change(third,'''                if (tx & 0x80000000u) ++txReturns; // Any ring return, not proof of delivery.
''' + third)
    change('    int status = join();',r'''    int status = join();
    if (encrypted)
        IOLog("PLR joinrx v1 gen=%u tier=%u phase=%u rc=%d skip1=%u skip3=%u busy=%u returns=%u\n",
              activeGeneration, rateTier, values[Phase], status, skippedFirst, skippedThird, txBusy, txReturns);''')
    return text
