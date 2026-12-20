#!/usr/bin/env python3
"""Build an ephemeral 22G100 Data fixture entirely under packages/d74ap/data.

The input is the already verified IPSW OS image. Never attach it, never request
ownership privileges, and never accept device paths. Output must be a new
directory under packages/d74ap. Only a freshly generated temporary CDR can have
its template ownership normalized. A second independent reader checks the result.
"""
import argparse
from collections import Counter
import hashlib
import json
import mmap
import os
from pathlib import Path
import re
import stat
import struct
import subprocess
import sys
from tempfile import TemporaryDirectory

BASE = Path(__file__).resolve().parent
WORK = BASE.parents[1] / 'work'
OS = WORK.parent / 'packages/d74ap/ipsw/22G100/OS.raw.dmg'
SOURCE_SHA = '7c71d87a4b9c83ee759b9c62868483e7aa48645c6805146f6659e0c20bfe5834'
SEVEN = Path(os.environ.get('SEVEN', str(WORK/'data-seed/tools/7zz-x64'))).resolve()
DARWIN = WORK / 'board/pinned/DarwinBoot/Test'
SCRIPTS = WORK / 'ios18/ci/scripts'
RAM = WORK / 'ios18/RamBlock-00a6e5d'
AUDIT = WORK / 'board/pinned/UniXNU-ace6t-ios27/probes/audit-apfs-image.py'
PAGE = 4096
SIZE = 2 * 1024**3
sys.dont_write_bytecode = True
sys.path[:0] = [str(DARWIN), str(SCRIPTS)]
import packed_ramdisk
from unixnu.config import parse_config
from unixnu.runtime import bind_seed, seed_uuid
from unixnu.util import Error


def check(ok, msg):
    if not ok:
        raise ValueError(msg)


def sha(path):
    with path.open('rb') as f:
        return hashlib.file_digest(f, 'sha256').hexdigest()


def save(path, obj):
    with path.open('x') as f:
        json.dump(obj, f, indent=2, sort_keys=True)
        f.write('\n')


def seven(command, image, *more, out=None):
    profile = '(version 1)(allow default)(deny network*)(deny file-write*)'
    if out:
        out.mkdir()
        profile += '(allow file-write* (subpath ' + json.dumps(str(out)) + '))'
    return subprocess.check_output(['/usr/bin/sandbox-exec', '-p', profile, SEVEN,
                                    command, '-tapfs', '-spd', *(['-o' + str(out)] if out else []),
                                    image, *more], text=True)


def mode(s):
    types = {'-': stat.S_IFREG, 'l': stat.S_IFLNK, 'd': stat.S_IFDIR}
    check(s[0] in types and len(s) == 10, 'unexpected mode ' + s)
    val = types[s[0]] | (stat.S_ISVTX if s[9] == 't' else 0)
    for i, (a, b) in enumerate(zip(s[1:].replace('t','x'), 'rwx' * 3)):
        check(a in (b, '-'), 'unexpected permission ' + s)
        if a == b:
            val |= 1 << (8-i)
    return val


def inventory(image, donor=False):
    extra = ('private/var', 'sbin/launchd') if donor else ()
    head, body = seven('l', image, '-slt', *extra).split('----------\n', 1)
    check('incompatible_features: NORMALIZATION_INSENSITIVE\n' in head,
          'requires a case-sensitive APFS volume')
    items, omitted, launchd = {}, 0, False
    for record in body.strip().split('\n\n'):
        row = dict(line.split(' = ', 1) for line in record.splitlines() if ' = ' in line)
        name = row['Path']
        if donor:
            if name == 'sbin/launchd':
                launchd = row['Mode'] == '-rwxr-xr-x' and int(row['Size']) == 577184
                continue
            check(name == 'private/var' or name.startswith('private/var/'), 'donor path escaped')
            name = str(Path(name).relative_to('private/var'))
            if 'staged_system_apps' in Path(name).parts:
                omitted += 1
                continue
        check(name and not Path(name).is_absolute() and '..' not in Path(name).parts and
              name not in items and not set(name) & set('*?@\n\r\\') and row['Alternate Stream'] == '-',
              'ambiguous path or stream ' + name)
        kind = row['Mode'][0]
        rec = dict(inode=int(row['iNode']), parent=int(row['Parent iNode']), kind=kind,
                   uid=int(row['User ID']), gid=int(row['Group ID']), mode=mode(row['Mode']))
        if kind == '-':
            rec['bytes'] = int(row['Size'])
        if kind == 'l':
            target = row['Symbolic Link']
            check(name == 'db/timezone/localtime' and target == '/var/db/timezone/zoneinfo/US/Pacific',
                  'unexpected link')
            rec['target'] = target
        items[name] = rec
    if donor:
        check(launchd and omitted == 15513 and
              Counter(i['kind'] for i in items.values()) == {'d':176, '-':41, 'l':1} and
              sum(i.get('bytes',0) for i in items.values()) == 637239, 'unexpected 22G100 template')
    else:
        check('volume_name: Data\n' in head and 'num_snapshots: 0\n' in head, 'unexpected volume')
    return items, omitted


def extract(image, items, temp, donor):
    files = sorted(k for k,v in items.items() if v['kind'] == '-')
    prefix = 'private/var/' if donor else ''
    selected = temp / 'files.txt'
    selected.write_text(''.join(prefix + k + '\n' for k in files))
    out = temp / 'extract'
    seven('x', image, '-y', '@' + str(selected), out=out)
    root = out / prefix
    check(not any(p.is_symlink() for p in out.rglob('*')), 'unexpected link from file-only extraction')
    check(sorted(str(p.relative_to(root)) for p in out.rglob('*') if p.is_file()) == files,
          'extracted files mismatch')
    for name in files:
        f = root / name
        check(f.stat().st_size == items[name]['bytes'], 'length mismatch ' + name)
        items[name]['sha256'] = sha(f)
    return root


def add_dirs(items):
    # From UniXNU make-data-seed.py. Preserve existing run and tmp metadata.
    new = []
    for name in ('keybags', 'mobile/tmp', 'tmp', 'run', 'containers/Bundle',
                 'containers/Data/System', 'containers/Shared/SystemGroup', 'containers/Temp'):
        path = Path(name)
        for p in [*reversed(path.parents), path]:
            if str(p) in items:
                check(items[str(p)]['kind'] == 'd', 'expected directory')
                continue
            uid = gid = 501 if str(p) == 'mobile/tmp' else 0
            perm = 0o700 if str(p) in ('mobile/tmp', 'keybags') else 0o755
            items[str(p)] = dict(kind='d', mode=stat.S_IFDIR | perm, uid=uid, gid=gid)
            new.append(str(p))
    check(items['tmp']['mode'] == stat.S_IFDIR | 0o1777, 'donor tmp must be sticky')
    return new


def populate(root, items):
    for name, item in items.items():
        if item['kind'] == 'd':
            (root / name).mkdir(parents=True, exist_ok=True)
    for name, item in items.items():
        p = root / name
        if item['kind'] == 'l':
            p.symlink_to(item['target'])
        else:
            p.chmod(stat.S_IMODE(item['mode']))


def checksum(block):
    # APFS Fletcher-64, same algorithm as UniXNU-ace6t-ios27 audit-apfs-image.py.
    a = b = 0
    mod = 0xffffffff
    for word in struct.unpack_from('<1022I', block, 8):
        a = (a + word) % mod
        b = (b + a) % mod
    lo = mod - (a + b) % mod
    hi = mod - (a + lo) % mod
    return struct.pack('<II', lo, hi)


def template_owners(fresh, temp, expected):
    """Restore portable POSIX metadata in a private scratch CDR.

    7-Zip ApfsHandler.cpp CNode::Parse and ReadMap supply the layout.
    Only expected inodes from the new image are eligible. This narrow fixture
    accepts only ordinary, non-hashed, 4 KiB APFS file-tree leaf pages.
    """
    check(fresh == temp / 'new.cdr' and fresh.lstat().st_nlink == 1 and
          stat.S_ISREG(fresh.lstat().st_mode) and fresh.stat().st_size == SIZE, 'invalid scratch CDR')
    observed, _ = inventory(fresh)
    check(set(observed) == set(expected) - {'.'},
          f'initial inventory mismatch {set(observed) ^ (set(expected)-{"."})}')
    by_id = {2: ('.', 1)}
    for name, rec in observed.items():
        check(rec['kind'] == expected[name]['kind'] and rec['inode'] not in by_id, 'unexpected entry')
        by_id[rec['inode']] = (name, rec['parent'])
    edits, seen = {}, set()
    with fresh.open('r+b') as f, mmap.mmap(f.fileno(), 0) as mm:
        check(mm[32:36] == b'NXSB' and struct.unpack_from('<I', mm, 36)[0] == PAGE, 'APFS required')
        candidates = {}
        for base in range(0, SIZE, PAGE):
            typ, sub = struct.unpack_from('<II', mm, base+24)
            if sub != 14 or typ not in (2, 3):   # OBJECT_TYPE_FSTREE
                continue
            block = mm[base:base+PAGE]
            xid, = struct.unpack_from('<Q', block, 16)
            flags, level, count, off, size = struct.unpack_from('<HHIHH', block, 32)
            if level:
                continue
            check(block[:8] == checksum(block) and flags in (2,3) and off == 0 and
                  8*count <= size < PAGE-56, 'unsupported APFS leaf')
            limit = PAGE - (40 if flags & 1 else 0)
            for i in range(count):
                ko, kl, vo, vl = struct.unpack_from('<4H', block, 56+8*i)
                kp, vp = 56+size+ko, limit-vo
                check(kp+kl <= limit and kl >= 8 and 56+size <= vp and vp+vl <= limit, 'bad APFS index')
                key, = struct.unpack_from('<Q', block, kp)
                inode = key & ((1 << 60) - 1)
                if key >> 60 != 3 or inode not in by_id:
                    continue
                check(kl == 8 and vl >= 92, 'bad inode')
                candidates.setdefault(inode, []).append((xid, base, vp))
        for inode, (name, parent) in by_id.items():
            found = sorted(candidates[inode], reverse=True)
            xid, base, vp = found[0]
            check(len(found) == 1 or (inode == 2 and xid > found[1][0]), 'ambiguous inode ' + name)
            block = edits.setdefault(base, bytearray(mm[base:base+PAGE]))
            check(struct.unpack_from('<QQ', block, vp) == (parent, inode), 'inode identity ' + name)
            before = struct.unpack_from('<IIH', block, vp+72)
            if inode != 2:
                check(before == tuple(observed[name][k] for k in ('uid','gid','mode')), 'reader disagreement')
            after = tuple(expected[name][k] for k in ('uid','gid','mode'))
            check(stat.S_IFMT(before[2]) == stat.S_IFMT(after[2]), 'inode type ' + name)
            if before != after:
                struct.pack_into('<IIH', block, vp+72, *after)
                seen.add(name)
        for base, block in edits.items():
            block[:8] = checksum(block)
            mm[base:base+PAGE] = block
        mm.flush()
    return dict(inodes=len(by_id), changed=len(seen), leaf_blocks=len(edits))


def check_content(raw, expected, tmp):
    observed, _ = inventory(raw)
    extract(raw, observed, tmp, False)
    check(set(observed) == set(expected) - {'.'}, 'output directory set')
    for name, rec in observed.items():
        for key in ('kind','bytes','target','mode','uid','gid','sha256'):
            check(rec.get(key) == expected[name].get(key), 'mismatch ' + key + ' ' + name)
    return dict(nonroot_entries=len(observed), files=sum(i['kind']=='-' for i in observed.values()),
                readback='7-Zip APFS, exact file bytes, modes, UID/GID and link target verified')


def binding(dbr, temp, uuid):
    class Ctx:
        tree = temp
        config_path = tree / '.config'
        def need_config(self):
            return parse_config(self.config_path.read_text())
    ctx = Ctx()
    link = temp / 'drivers/DarwinBoot/Test'
    link.parent.mkdir(parents=True)
    link.symlink_to(DARWIN, target_is_directory=True)
    check(seed_uuid(temp, dbr) == uuid, 'APFS and UniXNU UUID mismatch')
    wrong = '00000000-0000-0000-0000-000000000000'
    old = f'CONFIG_XNU_OWNER_DATA_VOLUME_UUID="{wrong}"\n'
    ctx.config_path.write_text(old)
    try:
        bind_seed(ctx, dbr)
    except Error as e:
        check('differs' in str(e) and ctx.config_path.read_text() == old, 'wrong UUID test')
    else:
        raise ValueError('accepted mismatched UUID')
    check(bind_seed(ctx, dbr, kernel_build=True) == uuid and bind_seed(ctx, dbr) == uuid and
          ctx.config_path.read_text() == old.replace(wrong, uuid), 'compile binding regression')
    return dict(mismatch_rejected=True, temporary_config=ctx.config_path.read_text().strip(),
                matching_accepted=True, actual_kernel_built=False)


def build(output):
    check(OS.is_file() and OS.lstat().st_size == 8170504192 and sha(OS) == SOURCE_SHA, 'donor SHA-256 mismatch')
    print('22G100 source hash OK', flush=True)
    refs = {p.name: sha(p) for p in (SEVEN, DARWIN/'packed_ramdisk.py', SCRIPTS/'unixnu/runtime.py',
                                    RAM/'SparseDisk.h', RAM/'NativeRamBlock.cpp', AUDIT)}
    with TemporaryDirectory(dir=output) as path:
        t = Path(path)
        items, skipped = inventory(OS, True)
        root = extract(OS, items, t, True)
        new = add_dirs(items)
        for rec in items.values():
            rec.pop('inode', None)
            rec.pop('parent', None)
        save(output / 'template.json', items)
        print('template extracted', flush=True)
        populate(root, items)
        cdr = t / 'new.cdr'
        subprocess.run(['/usr/bin/hdiutil', 'create', '-size','2048m', '-srcfolder', root,
                        '-layout','NONE','-fs','Case-sensitive APFS','-volname','Data',
                        '-format','UDTO','-nospotlight','-srcowners','any',cdr], check=True)
        owners = template_owners(cdr, t, items)
        raw = output / 'data.cdr'
        cdr.rename(raw)
    report = dict(build='22G100', source_sha256=SOURCE_SHA, tools_sha256=refs,
                  staged_system_apps_excluded=skipped, added_directories=new, metadata=owners)
    with (output / 'fsck.log').open('x') as log:
        subprocess.run(['/sbin/fsck_apfs', '-n', raw], stdout=log, stderr=subprocess.STDOUT, check=True)
    print('fsck OK', flush=True)
    with TemporaryDirectory(dir=output) as t:
        report['template_readback'] = check_content(raw, items, Path(t))
    apfs = output / 'apfs.json'
    subprocess.run([sys.executable,AUDIT,raw,apfs],check=True,stdout=subprocess.DEVNULL)
    disk = json.loads(apfs.read_text())
    vols = disk['checksum_valid_volume_superblocks']
    uuids = {v['uuid'] for v in vols}
    check(len(uuids) == 1 and all(v['name'] == 'Data' and v['role'] == 0 for v in vols)
          and disk['bytes'] == disk['scan_bytes'] == SIZE, 'inconsistent volume identity')
    uuid = report['uuid'] = uuids.pop()
    print('APFS OK', uuid, flush=True)
    dbr = output / 'data.dbr'
    report['packed'] = info = packed_ramdisk.pack(raw, dbr)
    check(info['sha256'] == disk['sha256'] and info['bytes'] == SIZE, 'packed roundtrip mismatch')
    with TemporaryDirectory(dir=output) as t:
        report['binding'] = binding(dbr,Path(t),uuid)
    save(output / 'seed.json', report)
    print(json.dumps(report, indent=2))


if __name__ == '__main__':
    if not __debug__: raise RuntimeError('Assertions required')
    os.umask(0o077)
    root=WORK.parent
    here=WORK/'island'
    vol=json.loads((here/'volumes.json').read_text())['OS']
    assert vol['dmg_matches_manifest'] and vol['image_sha256']==SOURCE_SHA
    assert SEVEN.is_file(), 'Set SEVEN to an APFS-capable 7zz executable'
    seed=root/'packages/d74ap/data'
    seed.mkdir(mode=0o700)
    build(seed)
    template=json.loads((seed/'template.json').read_text())
    assert len(template)==227
    report=json.loads((seed/'seed.json').read_text())
    assert report['source_sha256']==vol['image_sha256'] and report['template_readback']['files']==41
    assert report['packed']['encoded_sha256']==sha(seed/'data.dbr')
    assert report['binding']['matching_accepted'] and report['binding']['mismatch_rejected']
    result=dict(source_image_sha256=report['source_sha256'],template_items=len(template),
                staged_system_apps_excluded=report['staged_system_apps_excluded'],seed_path=str((seed/'data.dbr').relative_to(root)),
                seed_bytes=report['packed']['encoded_bytes'],seed_uuid=report['uuid'],seed_sha256=report['packed']['encoded_sha256'],
                template_readback=report['template_readback'],includes_personal_files=False)
    (here/'data.json').write_text(json.dumps(result,indent=2)+'\n')
    print(result)
