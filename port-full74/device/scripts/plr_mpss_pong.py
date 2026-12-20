# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Stage the exact 22G100 Pong QRTR protocol engine without its modem runtime."""
from hashlib import sha256
from pathlib import Path

PINS = {
    'PongModemQrtr.cpp': 'e1f97ea88aca071173342b9453e0bf40bb5456670d676a88f96345449368ebd5',
    'PongModemQrtr.h': '2f8c701252adabe551392f4e958756d6528b6d2c0e1a04331cc19df4f7be0ba1',
}


def stage(source: Path, out: Path):
    source, out = Path(source).resolve(), Path(out).resolve()
    if source == out:
        raise ValueError('Pong staging directory must be distinct')
    inputs = {name: (source / name).read_bytes() for name in PINS}
    if {name: sha256(data).hexdigest() for name, data in inputs.items()} != PINS:
        raise ValueError('unexpected Pong QRTR sources')
    body = inputs['PongModemQrtr.cpp']
    for old, new in (
            (b'flow={node,port,0,true}', b'flow={node,port,0,true,0}'),
            (b'#include <string.h>', b'#ifdef KERNEL\n#include <libkern/libkern.h>\n'
                                     b'#else\n#include <string.h>\n#endif')):
        if body.count(old) != 1:
            raise ValueError('unexpected Pong QRTR adapter anchor')
        body = body.replace(old, new)
    # The PLR110 observer has its own narrow telemetry contract. Do not
    # compile upstream registration tracing or log any unmatched lookup.
    left, right = body.index(b'void registrationTrace('), body.index(b'int emit(')
    body = body[:left] + body[right:body.index(b'void pong_modem_qrtr_report_registration(')]
    body = b''.join(line for line in body.splitlines(keepends=True) if not
                    line.lstrip().startswith((b'registrationTrace(', b'IOLog(', b'#include <IOKit/',
                                             b'#include <kern/clock.h>')))
    if any(x in body for x in (b'registrationTrace(', b'IOLog(', b'registration_trace', b'printf(')):
        raise ValueError('Pong diagnostic hook remained')
    inputs['PongModemQrtr.cpp'] = body
    out.mkdir(parents=True, exist_ok=True)
    for name, data in inputs.items():
        target = out / name
        if target.is_symlink() or (target.exists() and target.stat().st_nlink != 1):
            raise ValueError('refusing linked Pong staging target')
        target.write_bytes(data)
    return {name: sha256(data).hexdigest() for name, data in inputs.items()}


if __name__ == '__main__':
    import argparse
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--source', type=Path, required=True)
    parser.add_argument('--stage', type=Path, required=True)
    args = parser.parse_args()
    print(stage(args.source, args.stage))
