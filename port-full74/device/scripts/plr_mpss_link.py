# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Derive an isolated C11 MPSS IPCRTR transport from the pinned GLINK core."""
from hashlib import sha256
from pathlib import Path

PINS = {'c': 'b58255d47f1bc460d0aef2ac20a1ce0109d7e428f618414a7f806d1d278f070c',
        'h': 'e0e79c5a5c82ec92f89e5c383d3db38d1b15a4ad62d3f8e038554eed6209451e'}


def stage(root: Path, out: Path):
    src = root / 'work/board/pinned/UniXNU-ace6t-ios27/board/package/Adsp'
    out.mkdir(exist_ok=True, parents=True)
    for ext, expected in PINS.items():
        data = (src / ('QcomGlink.' + ext)).read_bytes()
        if sha256(data).hexdigest() != expected:
            raise ValueError('unexpected pinned GLINK source for MPSS')
        text = data.decode()

        def change(old, new, count=1):
            nonlocal text
            if text.count(old) != count:
                raise ValueError('unexpected GLINK anchor ' + old)
            text = text.replace(old, new)

        if ext == 'h':
            change('uint32_t fill;', 'uint32_t fill, remaining;')
        else:
            # Consume published RX bytes only after acquiring the peer's
            # producer index. Likewise acquire its tail before reusing TX bytes.
            change('    rx_peek(&g->rx, 0, m, 8);',
                   '    barrier();\n    rx_peek(&g->rx, 0, m, 8);')
            change('    uint32_t head = *f->head;',
                   '    barrier();\n    uint32_t head = *f->head;')
            change('static int advertise(', '''/* Ten C11 RX intents. The allocation is fixed and checked at channel creation. */
static uint32_t capacity(unsigned i) { return i < 5 ? 2048u : (i < 8 ? 8192u : 17408u); }
static uint32_t start(unsigned i) {
    return i < 5 ? i * 2048u : (i < 8 ? 10240u + (i - 5) * 8192u : 34816u + (i - 8) * 17408u);
}

static int advertise(''')
            change('    if (!name || !client ||', '    if (intent_count != 10 || intent_size != 17408) return 0;\n    if (!name || !client ||')
            change('put32(m + 8, c->intent_size);', 'put32(m + 8, capacity(index));')
            change('c->storage + (size_t)index * c->intent_size', 'c->storage + start(index)', 2)
            change('if (!c->local[k].advertised && !c->local[k].busy) {',
                   'if (param2 <= capacity(k) && !c->local[k].advertised && !c->local[k].busy) {')
            change('c->local[i].fill = 0;', 'c->local[i].fill = c->local[i].remaining = 0;')
            change('if (avail < 16 + chunk) return 0;', 'if (avail < align8(16 + chunk)) return 0;')
            change('''if ((uint64_t)fill + chunk + left > c->intent_size) {
            g->dropped++;
            fill = 0;
        } else {''', '''if (!chunk || !c->up ||
            (cmd == QCOM_GLINK_TX_DATA ? c->local[index].fill != 0 :
                (!fill || (uint64_t)chunk + left != c->local[index].remaining)) ||
            (uint64_t)fill + chunk + left > capacity(index)) {
            return QcomGlinkCorrupt;
        }
        c->local[index].remaining = left;
        {''')
            change('''                if (command(g, reuse ? QCOM_GLINK_RX_DONE_W_REUSE : QCOM_GLINK_RX_DONE, c->lcid, liid) == QcomGlinkOk && !reuse)
                    c->local[index].advertised = 0;''','''                if (command(g, reuse ? QCOM_GLINK_RX_DONE_W_REUSE : QCOM_GLINK_RX_DONE, c->lcid, liid) != QcomGlinkOk)
                    return QcomGlinkCorrupt; /* never silently lose RX credits */
                if (!reuse) c->local[index].advertised = 0;''')
            change('if (align8(16 + length) >', 'if (length > 17408u || align8(16 + length) >')
        # Do not change the common code or ABI shared by ADSP, WPSS and SOCCP.
        text = text.replace('QcomGlink', 'PlrMpssGlink').replace('qcom_glink_', 'plr_mpss_glink_')
        text = text.replace('QCOM_GLINK_', 'PLR_MPSS_GLINK_')
        (out / ('PlrMpssGlink.' + ext)).write_text(text)


if __name__ == '__main__':
    import argparse
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--stage', type=Path, required=True)
    args = parser.parse_args()
    stage(Path(__file__).resolve().parents[3], args.stage)
