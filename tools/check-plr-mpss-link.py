#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Compile and really link the independent MPSS client into a disposable XNU.
The resulting link is deleted. No device, SMEM, boot image or hardware is used.
"""
import json
from pathlib import Path
import runpy
import tempfile

root = Path(__file__).resolve().parents[1]
board = root / 'port-full74/device'
bridge = runpy.run_path(str(root / 'tools/check-plr-bridge.py'))
stage = runpy.run_path(str(board / 'scripts/plr_mpss_link.py'))['stage']
cpp = """// Local compile/link test. No registration, constructor or IOService.
#include "PlrMpssGlink.c"
#include "PlrMpssQmux.hpp"
#include "PlrMcfgReadOnly.hpp"
#include "PlrRmtfsRam.hpp"
extern "C" unsigned plr58_mpss_qmux(plrmpss::Qmux *q, unsigned channel, const uint8_t *p,
    size_t n, uint32_t timeout, plrmpss::Qmux::Reply *reply) {
    return unsigned(q->submit(channel, p, n, timeout, *reply));
}
extern "C" bool plr58_mpss_bind(plrmpss::Qmux *q, plrmpss::Link *s) { return q->bind(*s); }
extern "C" bool plr58_mpss_take(plrmpss::Qmux *q, unsigned kind, plrmpss::Qmux::Completion *out) {
    return kind < 4 && q->take(static_cast<plrmpss::Query>(kind), *out);
}
extern "C" unsigned plr58_mcfg_request(const uint8_t *p, size_t n, plrmcfg::Plan *plan) {
    return unsigned(plrmcfg::parse(p, n, *plan));
}
extern "C" unsigned plr58_ram_read(plrrmtfs::Store *s, uint32_t node, plrrmtfs::Handle handle,
    const plrrmtfs::Vector *ops, size_t n, uint8_t *data, size_t bytes) {
    return unsigned(plrrmtfs::read(*s, node, handle, ops, n, data, bytes));
}
extern "C" unsigned plr58_ram_overlay(plrrmtfs::Store *s, uint32_t node, plrrmtfs::Handle handle,
    const plrrmtfs::Vector *ops, size_t n, const uint8_t *data, size_t bytes) {
    return unsigned(plrrmtfs::write(*s, node, handle, ops, n, data, bytes));
}
extern "C" bool plr58_mpss_link_attach(plrmpss::Link *s, PlrMpssGlink *g,
    uint32_t node, uint32_t port) { return s->attach(*g, node, port); }
extern "C" bool plr58_mpss_link_poll(plrmpss::Link *s, uint64_t ms) { return s->poll(ms); }
extern "C" bool plr58_mpss_query(plrmpss::Link *s, unsigned q, uint16_t t, uint32_t timeout) {
    return q < 4 && s->request(static_cast<plrmpss::Query>(q), t, timeout);
}
"""
if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='plr58-link-') as folder:
        out = Path(folder).resolve()
        stage(root, out)
        src = out/'offline.cpp'
        target = bridge['Target'](out)
        # R59 may already supply the seven GLINK entry points. Reuse them
        # only when both generated inputs match this exact board build.
        installed = '_plr_mpss_glink_send' in target.external
        if installed:
            for ext in ('c','h'):
                f = out/('PlrMpssGlink.'+ext)
                recorded = target.record['checks']['peripherals']['adapted'][f.name]
                bridge['require'](bridge['sha'](f) == recorded == bridge['sha'](
                    target.folder/'plr-peripherals'/f.name), 'GLINK source mismatch')
        src.write_text(cpp.replace('"PlrMpssGlink.c"', '"PlrMpssGlink.h"') if installed else cpp)
        baseline = target.link('baseline')
        client = target.compile('mpss', src, [out, board/'package'])
        target.verify()
        if client.get('linked'):
            symbols = bridge['names'](out/'mpss.macho', '-j')
            for entry in ('_plr58_mpss_link_attach', '_plr58_mpss_link_poll', '_plr58_mpss_query',
                          '_plr58_mpss_qmux', '_plr58_mpss_bind', '_plr58_mpss_take',
                          '_plr58_mcfg_request', '_plr58_ram_read', '_plr58_ram_overlay',
                          '_plr_mpss_glink_send', '_qcom_glink_send'):
                bridge['require'](entry in symbols, 'link missing ' + entry)
        print(json.dumps(dict(target='arm64e-apple-ios18.6.0', kernel=target.native['sha256'],
                              baseline=baseline, client=client, glink_in_kernel=installed, packaged=False, hardware=False), indent=2))
        if not client.get('linked'):
            raise SystemExit(1)
