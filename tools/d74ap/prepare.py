"""Run in a fresh checkout. No device, boot, network upload or flash commands."""
import argparse
import hashlib
import os
from pathlib import Path
import subprocess
import sys

kit = Path(__file__).resolve().parent
root = kit.parents[1]
steps = {
    'images': ['audit', 'volumes'],
    'abi': ['contract', 'provider'],
    'data': ['data'],
    'pack': ['pack'],
    'plan': ['plan', 'media'],
}
checks = {
    'pmgr-122817/d74ap.json': '0d4c1b451e6bd39933c17926ab61a00074d5f5b8a58b4eeef46f42a6db0349ea',
    'watchdog-081645/provider.json': '2b5c375d4bcdd4c96000691cf921564d419dc14217e1908c42dac23980691c73',
}


def main():
    if not __debug__ or sys.version_info < (3, 11):
        raise SystemExit('Use Python 3.11+ without -O')
    os.umask(0o077)
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('step', choices=[*steps, 'all'])
    parser.add_argument('--stage', action='store_true', help='also materialize V00..V37 for plan/all')
    args = parser.parse_args()
    if args.stage and args.step not in ('plan', 'all'):
        parser.error('--stage requires plan or all')
    selected = list(steps) if args.step == 'all' else [args.step]
    for name in ['work/island', 'work/fw-d74', 'packages/d74ap', 'work/full74/evidence']:
        candidate = root/name
        for path in [candidate, *candidate.parents]:
            if path == root:
                break
            if path.is_symlink():
                raise SystemExit(f'Refusing linked output {path.relative_to(root)}')
    if 'images' in selected:
        for path in ('packages/d74ap', 'work/island/audit.json', 'work/fw-d74/out/media.json'):
            if (root/path).exists():
                raise SystemExit(f'Use a fresh checkout, found {path}')
    if 'pack' in selected and (root/'work/island/policy.json').exists():
        raise SystemExit('Existing pack detected. Use a fresh checkout.')
    for phase in selected:
        for module in steps[phase]:
            cmd = [sys.executable, '-B', kit/(module+'.py')]
            if module == 'media' and args.stage:
                cmd.append('--stage')
            subprocess.run(cmd, cwd=root, check=True)
        if phase == 'abi':
            for name, expected in checks.items():
                actual = hashlib.sha256((root/'work/full74/evidence'/name).read_bytes()).hexdigest()
                if actual != expected:
                    raise SystemExit(f'ABI mismatch {name}')
                print(name, actual)
        print('PASS', phase, flush=True)


if __name__ == '__main__':
    main()
