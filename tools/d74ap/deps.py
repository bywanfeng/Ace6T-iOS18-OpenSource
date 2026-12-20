"""Install just the pinned source checkouts and local header copies for this kit."""
import argparse
import json
from pathlib import Path
import subprocess as sp

kit = Path(__file__).resolve().parent
root = kit.parents[1]
upstream = [
    'work/ios18/ci', 'work/ios18/RamBlock-00a6e5d', 'work/ios18/XnuPrelink-34c8064',
    'work/board/pinned/DarwinBoot', 'work/board/pinned/UniXNU-ace6t-ios27',
    'work/board/pinned/RamBlock', 'work/board/pinned/ShengUfs',
    'work/board/ramroot/VerifiedRoot',
]
vendor = {
    'RamBlock': ['LICENSE', 'SparseDisk.h'],
    'ShengUfs': ['LICENSE', 'RootPublication.h', 'RootWindowRead.h'],
    'VerifiedRoot': ['LICENSE', 'include/verified_root.h', 'src/verified_root.c', 'tests/openssl_provider.c'],
}


def reject_links(dst):
    for path in [dst, *dst.parents]:
        if path == root:
            break
        if path.is_symlink():
            raise SystemExit(f'Refusing linked output {path}')


def install(src, dst):
    reject_links(dst)
    content = src.read_bytes()
    if dst.is_symlink() or (dst.exists() and dst.read_bytes() != content):
        raise SystemExit(f'Refusing to replace {dst}')
    if not dst.exists():
        dst.parent.mkdir(parents=True, exist_ok=True)
        with dst.open('xb') as f:
            f.write(content)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--apply', action='store_true', help='fetch missing checkouts and install local copies')
    args = parser.parse_args()
    repos = json.loads((root/'deps/manifest.json').read_text())['repositories']
    pins = {x['path']: x for x in repos}
    for name in upstream:
        dest = root/name
        reject_links(dest)
        row = pins[name]
        print(name, row['commit'], flush=True)
        if not dest.exists():
            if not args.apply:
                continue
            dest.parent.mkdir(parents=True, exist_ok=True)
            sp.run(['git', 'clone', '--filter=blob:none', '--no-checkout', row['url'], dest], check=True)
            sp.run(['git', '-C', dest, 'checkout', '--detach', row['commit']], check=True)
        git = ['git', '-C', dest]
        if sp.check_output(git+['rev-parse', 'HEAD'], text=True).strip() != row['commit']:
            raise SystemExit(f'Unexpected checkout {name}')
        sp.run(git+['diff', '--quiet', 'HEAD', '--'], check=True)
    if not args.apply:
        return
    for name, files in vendor.items():
        src = root/'work/board'/('ramroot' if name == 'VerifiedRoot' else 'pinned')/name
        for item in files:
            install(src/item, root/'work/board/ramroot/host/vendor'/name/Path(item).name)
    for f in (kit/'abi').glob('*.json'):
        install(f, root/'work/island'/f.name)


if __name__ == '__main__':
    main()
