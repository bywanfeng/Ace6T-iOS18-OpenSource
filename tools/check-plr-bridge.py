#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Read the D74 22G100 IOABP call shapes and test isolated board link boundaries.

No downloads, mounts, device operations, modem commands or execution of foreign code.
Requires trusted local Apple images. The linker uses trusted, locally generated XNU
records. Compiler and linker subprocesses may only write to a temporary workspace.
"""
import argparse
import bisect
import ctypes
from functools import lru_cache
import hashlib
import json
import os
from pathlib import Path
import plistlib
import re
import shlex
import struct
import subprocess
import sys
import tarfile
import tempfile
import uuid

if not __debug__:
    raise SystemExit('Run without -O. APFS reader assertions must be enabled.')
sys.dont_write_bytecode = True
ROOT = next(p for p in Path(__file__).resolve().parents if (p / 'port-full74/device/board.toml').is_file())
SCRATCH = ROOT / 'work/r58-scratch/bridge'
IMAGES = ROOT / 'packages/d74ap/ipsw/22G100'
sys.path.insert(0, str(ROOT / 'port-full74/device/scripts'))
from plr_apfs_ro import APFSVolume, _get_libcomp

# Codeload commit, then digest of relative paths and contents of the selected source files.
PINS = {
    'qcom': ('22109ca67af785d751fa671517085ed6903aa885', '7edb389d665a9d0c541bc613e3bb5533193e2d7a21ef2efe0cae0c94fdcf0338'),
    'sdx': ('d9af5fa67daa0610aaed5bac454368c83d170ce0', '3632c72f02a0a0b58e9e4a45a3317f7abfff1354241b3fa54925c0ff710ebe7b'),
    'xigua': ('4f4f083a2cd264c439ff4043e82aeb847ab0107b', '0b60a4d37ab42d2ea9ca6d045a1920996fa4050f82136b6c04a94ad67e950949'),
    'fuxi': ('919ac5df06e4b7ac921d0f834c1a0853b2b160c7', 'ecc7bbb349add334ff8fc294b2d868842c609ca8626382841d8cd0281c5b3569'),
    'pong': ('817a2854bec6dad7a70ad6456dac1ad3274ca345', '91fc51823896ab2dc5e7c9a8529be1588fee7c1adc7284982231174572587a0b'),
}
DYLD = '/System/Library/Caches/com.apple.dyld/dyld_shared_cache_arm64e'
LIB = '/usr/lib/'
IOKIT = '/System/Library/Frameworks/IOKit.framework/Versions/A/IOKit'
CACHE_UUID = 'f4396c50-3779-3662-affa-0d6fa3e22fd5'


def require(ok, message):
    if not ok:
        raise ValueError(message)


def sha(path):
    with path.open('rb') as f:
        return hashlib.file_digest(f, 'sha256').hexdigest()


def inode(vol, path):
    hit = vol.lookup(path)
    require(hit and hit[1] == 8, f'missing file {path}')
    return hit[0]


def unpack(fmt, data, off=0):
    return struct.unpack_from('<' + fmt, data, off)


def cstring(data, offset):
    return data[offset:data.index(0, offset)].decode()


def commands(data):
    magic, cpu, _, _, n, total = unpack('6I', data)
    require(magic == 0xfeedfacf and cpu == 0x100000c and n <= 512 and total <= len(data)-32, 'unexpected Mach-O')
    off = 32
    for _ in range(n):
        kind, size = unpack('II', data, off)
        require(8 <= size <= total + 32 - off, 'truncated load command')
        yield kind, data[off:off+size]
        off += size
    require(off == total+32, 'load command size mismatch')


def dependencies(data):
    return {Path(cstring(cmd, unpack('I', cmd, 8)[0])).name for kind, cmd in commands(data)
            if kind in (0xc, 0x80000018, 0x8000001f, 0x80000023)}


def os_profile():
    vol = APFSVolume(str(IMAGES / 'OS.raw.dmg'))
    try:
        def read(name):
            return vol.read_file(inode(vol, name))

        version = plistlib.loads(read('/System/Library/CoreServices/SystemVersion.plist'))
        require(version['ProductBuildVersion'] == '22G100' and version['ProductVersion'] == '18.6.2', 'wrong D74 OS')
        jobs = [plistlib.loads(read('/System/Library/LaunchDaemons/com.apple.CommCenter' + suffix + '.plist'))
                for suffix in ('', '-noncellular')]
        path = '/System/Library/Frameworks/CoreTelephony.framework/Support/CommCenter'
        require(all(j['ProgramArguments'][0] == path and j['Label'] == 'com.apple.CommCenter' for j in jobs)
                and jobs[0].get('_LimitLoadToDeviceTree') == jobs[1].get('_LimitLoadFromDeviceTree') == 'baseband',
                'unexpected cellular launch gates')
        cc = read(path)
        hal_dir = '/System/Library/Audio/Plug-Ins/HAL/BasebandVoice.driver/'
        info = plistlib.loads(read(hal_dir + 'Info.plist'))
        require(info['CFBundleIdentifier'] == 'com.apple.WirelessIPC.audio.BasebandVoice', 'wrong voice bundle')
        hal = read(hal_dir + 'BasebandVoice')
        require({'AppleBasebandManager', 'AppleBasebandServices'} <= dependencies(cc) and
                'libWirelessAudioIPC.dylib' in dependencies(hal), 'unexpected telephony dependencies')
        return dict(commcenter_sha256=hashlib.sha256(cc).hexdigest(), shared_commcenter_label_and_program=True,
                    opposite_device_tree_gate='baseband', voice_bundle=info['CFBundleIdentifier'],
                    voice_sha256=hashlib.sha256(hal).hexdigest(),
                    voice_publish_limit_strings=all(b'BVCanPublishBasebandVoice: NO (' + s in hal
                                                     for s in (b'I2S device present', b'not supported')))
    finally:
        vol.close()


class Cache:
    """D74 dyld catalog. Use the system LZBITMAP decoder for type 14 linkedit blocks."""
    def __init__(self, volume):
        self.vol = volume
        main = self.vol.read_file(inode(self.vol, DYLD))
        require(str(uuid.UUID(bytes=main[88:104])) == CACHE_UUID, 'different D74 dyld cache')
        base, = unpack('Q', main, 0xe0)
        self.parts = [(base, '', main[88:104])]
        offset, count = unpack('II', main, 0x188)
        require(count == 66, 'unexpected cache part count')
        for i in range(count):
            uid, delta, suffix = unpack('16sQ32s', main, offset+56*i)
            self.parts.append((base+delta, suffix.rstrip(b'\0').decode(), uid))
        self.parts.sort()
        self.images = {}
        offset, count = unpack('II', main, 0x1c0)
        require(count == 3878, 'unexpected cache image count')
        for i in range(count):
            addr, _, _, pos, _ = unpack('QQQII', main, offset+32*i)
            self.images[cstring(main, pos)] = addr

    @lru_cache(16)
    def bitmap(self, node, index):
        xattrs = self.vol.read_xattrs(node)
        kind, hdr = xattrs['com.apple.decmpfs']
        magic, compression, size = unpack('IIQ', hdr)
        require((kind, magic, compression) == ('embedded', 0x636d7066, 14), 'expected LZBITMAP')
        kind, (rf, length) = xattrs['com.apple.ResourceFork']
        start, stop = unpack('II', self.vol.read_range(rf, index*4, 8))
        n = min(65536, size-index*65536)
        require(kind == 'stream' and 0 < n and start < stop <= length and stop-start <= 65552, 'invalid bitmap range')
        raw = self.vol.read_range(rf, start, stop-start)
        buf = ctypes.create_string_buffer(n)
        require(_get_libcomp().compression_decode_buffer(buf, n, raw, len(raw), None, 0x702) == n,
                'short LZBITMAP block')
        return buf.raw

    def read(self, node, pos, size):
        require(pos >= 0 and 0 < size <= 4*1024**2, 'cache read out of bounds')
        try:
            result = self.vol.read_file_range(node, pos, size)
        except KeyError as exc:
            if exc.args != (14,):
                raise
            blocks = range(pos // 65536, (pos+size-1)//65536+1)
            result = b''.join(self.bitmap(node, i) for i in blocks)[pos%65536:pos%65536+size]
        require(len(result) == size, 'short cache read')
        return result

    @lru_cache(18)
    def mappings(self, index):
        _, suffix, uid = self.parts[index]
        node = inode(self.vol, DYLD + suffix)
        hdr = self.read(node, 0, 8192)
        require(uid == hdr[88:104], 'mixed dyld subcache')
        offset, count = unpack('II', hdr, 0x138)
        require(offset + count*56 <= len(hdr), 'unexpected cache mapping table')
        return node, [unpack('QQQ', hdr, offset+56*i) for i in range(count)]

    def memory(self, addr, size):
        index = bisect.bisect_right(self.parts, (addr, '\uffff', b''))-1
        require(index >= 0, 'address outside cache')
        node, mappings = self.mappings(index)
        for start, n, pos in mappings:
            if start <= addr and addr+size <= start+n:
                return self.read(node, pos+addr-start, size)
        raise ValueError('no matching dyld mapping')

    def header(self, name):
        return self.memory(self.images[name], 8192)

    def library(self, name):
        hdr = self.header(name)
        segs, sections = {}, {}
        for kind, cmd in commands(hdr):
            if kind == 0x19:
                segment, addr, _, pos = unpack('16sQQQ', cmd, 8)
                segs[segment.rstrip(b'\0')] = (addr, pos)
                for i in range(unpack('I', cmd, 64)[0]):
                    sec, _, address, size = unpack('16s16sQQ', cmd, 72+80*i)
                    sections[sec.rstrip(b'\0')] = (address, size)
            elif kind == 0x80000033:
                offset, size_trie = unpack('II', cmd, 8)
        vm, pos = segs[b'__LINKEDIT']
        trie = self.memory(vm+offset-pos, size_trie)
        return sections, exports(trie, self.images[name])


def exports(data, base):
    """Collect public definitions from LC_DYLD_EXPORTS_TRIE. Skip reexports."""
    def number(i):
        value = 0
        for shift in range(0, 64, 7):
            byte = data[i]
            i += 1
            value |= (byte & 127) << shift
            if not byte & 128:
                return value, i
        raise ValueError('oversized ULEB128')

    symbols, seen = {}, set()
    stack = [(0, '')]
    while stack:
        offset, prefix = stack.pop()
        require(offset not in seen and len(prefix) < 4096, 'unexpected export trie')
        seen.add(offset)
        length, start = number(offset)
        if length:
            flags, cursor = number(start)
            if not flags & 8:
                symbols[prefix] = base+number(cursor)[0]
        cursor = start+length+1
        for _ in range(data[cursor-1]):
            edge = cstring(data, cursor)
            dest, cursor = number(cursor+len(edge.encode())+1)
            stack.append((dest, prefix+edge))
    return symbols


def signed(value, bits):
    return value-(1 << bits) if value >> (bits-1) else value


def abp_calls(cache):
    # Only accept this specific unmodified text. Recognize its direct dyld
    # branch islands and the adjacent MOV immediates, not arbitrary code.
    sections, symbols = cache.library(LIB + 'libIOABP.dylib')
    base, size = sections[b'__text']
    text = cache.memory(base, size)
    text_sha = hashlib.sha256(text).hexdigest()
    require(text_sha == '3be36c9e64848c3f6c88fe4722679b3072b9a9a6414bdcfe0def0b2b56cb4ec8',
            'unknown IOABP text, recheck call sites')
    strings = cache.memory(*sections[b'__cstring']).split(b'\0')
    require({b'AppleBasebandPCIControl', b'AppleBasebandPCIInterface', b'ABPInterfaceProtocol'} <= set(strings),
            'Apple service names differ')
    addresses = sorted((addr, name) for name, addr in symbols.items())
    exports_api = {addr: name for name, addr in cache.library(IOKIT)[1].items()
                   if name.startswith(('_IOConnectCall', '_IOServiceOpen'))}

    @lru_cache(None)
    def api(target):
        adrp, add, br = unpack('III', cache.memory(target, 12))
        if (adrp & 0x9f00001f, add & 0xffc003ff, br) != (0x90000010, 0x91000210, 0xd61f0200):
            return None
        delta = signed(((adrp >> 5 & 0x7ffff) << 2) | (adrp >> 29 & 3), 21)
        return exports_api.get((target & ~4095) + delta*4096 + (add >> 10 & 4095))

    found = {'interface': {}, 'control': {}}
    opens = {}
    words = unpack(f'{size//4}I', text)
    for i, op in enumerate(words):
        if op >> 26 != 0x25:  # BL
            continue
        pc = base + 4*i
        label = addresses[bisect.bisect_right(addresses, (pc, '\uffff'))-1][1]
        if label.startswith('__ZN10IOABPClass'):
            kind = 'interface'
        elif label.startswith('__ZN17IOABPControlClass'):
            kind = 'control'
        else:
            continue
        target = pc + 4*signed(op & 0x3ffffff, 26)
        if base <= target < base+size:
            continue
        name = api(target)
        if not name:
            continue
        values = {}
        for w in reversed(words[max(i-15, 0):i]):
            if w >> 26 in (0x05, 0x25):
                break
            if w & 0x7fe00000 == 0x52800000:  # MOVZ Rd, #imm16
                values.setdefault(w & 31, w >> 5 & 65535)
            elif w & 0x7fffffe0 == 0x2a1f03e0:  # MOV Rd, ZR
                values.setdefault(w & 31, 0)
        if name == '_IOServiceOpen':
            require(kind not in opens and values[2] == 0, 'unexpected open type')
            opens[kind] = values[2]
            continue
        require(name in ('_IOConnectCallAsyncScalarMethod', '_IOConnectCallMethod',
                         '_IOConnectCallScalarMethod'), 'unexpected IOKit call')
        async_call = 'Async' in name
        count = values[6 if async_call else 3]
        row = found[kind].setdefault(values[1], dict(scalars=count))
        key = 'async_ref_words' if async_call else 'sync'
        require(row['scalars'] == count and key not in row, 'ambiguous selector shape')
        row[key] = values[4] if async_call else True
    for kind, expected, asynchronous in [('interface', 13, {2, 3, 4, 6, 7, 8, 9, 10, 11, 12}),
                                         ('control', 4, {2})]:
        require(kind in opens and set(found[kind]) == set(range(expected)), f'incomplete {kind}')
        require({s for s, row in found[kind].items() if row.get('async_ref_words') == 3} == asynchronous,
                'unexpected asynchronous reference shape')
        require({s for s, row in found[kind].items() if row.get('sync')} ==
                ({0, 1, 2, 3, 4, 5} if kind == 'interface' else {0, 1, 3}), 'unexpected synchronous calls')
    return dict(uuid=CACHE_UUID, ioabp_text_sha256=text_sha, open_type=opens, **found)


def apple_abi():
    result = os_profile()
    vol = APFSVolume(str(IMAGES / 'SystemOS.raw.dmg'))
    try:
        cache = Cache(vol)
        result.update(abp_calls(cache))
        for source, dest in [('libWirelessAudioIPC', 'libPCITransport'), ('libBasebandManager', 'libPCITransport'),
                             ('libPCITransport', 'libIOABP')]:
            require(dest+'.dylib' in dependencies(cache.header(LIB+source+'.dylib')), f'{source} dependency changed')
        sections, _ = cache.library(LIB+'libPCITransport.dylib')
        tokens = set(cache.memory(*sections[b'__cstring']).split(b'\0'))
        return result, tokens
    finally:
        vol.close()


def source_tree(tag, folder, temp):
    """Only materialize ordinary source files from a pinned, locally supplied archive."""
    revision, expected = PINS[tag]
    files = {}
    with tarfile.open(folder / (tag+'.tgz'), 'r:gz') as archive:
        require(archive.pax_headers.get('comment') == revision, f'{tag} commit mismatch')
        for member in archive:
            p = Path(*Path(member.name).parts[1:])
            if not member.isfile() or (p.suffix not in ('.cpp', '.c', '.h', '.hpp', '.inc', '.inl') and p.name != 'LICENSE'):
                continue
            if tag == 'xigua' and not p.is_relative_to('kernel/modem') and p.name != 'LICENSE':
                continue
            if tag == 'fuxi' and not p.is_relative_to('drivers/QcomBaseband'):
                continue
            require(p.parts and '..' not in p.parts and not p.is_absolute() and str(p) not in files and
                    member.size < 2*1024**2 and sum(map(len, files.values())) + member.size < 8*1024**2,
                    'invalid source entry')
            files[str(p)] = archive.extractfile(member).read()
    digest = hashlib.sha256()
    for name in sorted(files):
        digest.update(name.encode()+b'\0'+hashlib.sha256(files[name]).digest())
    require(digest.hexdigest() == expected, f'{tag} selected source digest mismatch')
    for name, data in files.items():
        out = temp / tag / name
        out.parent.mkdir(parents=True, exist_ok=True)
        with out.open('xb') as f:
            f.write(data)
    return temp / tag


def compare_header(header, apple, tokens):
    text = header.read_text()
    channel_names = re.findall(r'{\s*\d+, "([a-z0-9_]+)" }', text)
    require(len(channel_names) == 18 and all(name.encode() in tokens for name in channel_names), 'channel literals differ')
    count = int(re.search(r'CBH_ASYNC_REFERENCE_WORDS\s+(\d+)u', text)[1])
    for kind in ('interface', 'control'):
        table = text.split('cbh_'+kind+'_methods[] = {', 1)[1].split('};', 1)[0]
        rows = re.findall(r'{\s*(\d+),\s*(\d+),\s*(-?\d+),', table)
        require(len(rows) == len(apple[kind]), 'selector count mismatch')
        for index, (key, scalars, completion) in enumerate(rows):
            row = apple[kind][index]
            require(index == int(key) and int(scalars) == row['scalars'] and
                    (count if int(completion) != -1 else None) == row.get('async_ref_words'), 'selector mismatch')
    return dict(declared_selectors=17, channel_literals_found=len(channel_names),
                channel_numbers_checked=False, callback_output_shape_checked=False)


def names(obj, flag):
    return set(subprocess.check_output(['nm', flag, obj], text=True, timeout=30).splitlines())


def local_file(path):
    resolved = (ROOT / path).resolve()
    require(resolved.is_relative_to((ROOT / 'port-full74/out').resolve()) and resolved.is_file(), 'unexpected build path')
    return resolved


def fileset(path):
    rows = [cstring(cmd, unpack('I', cmd, 24)[0]) for kind, cmd in commands(path.read_bytes()) if kind == 0x80000035]
    return dict(entries=len(rows), baseband=[s for s in rows if 'baseband' in s.lower()])


class Target:
    def __init__(self, temp):
        self.temp = temp
        self.native = json.loads((ROOT / 'port-full74/native.json').read_bytes())
        self.kernel = local_file(self.native['native'])
        self.directory = self.kernel.parent
        self.folder = self.kernel.parents[3] / 'plr-touch'
        self.record = json.loads((self.folder / 'build.json').read_bytes())
        self.collection = json.loads((ROOT / 'port-full74/collection.json').read_bytes())
        self.built = local_file(self.collection['file'])
        self.verify()
        self.unit, = [r for r in self.record['records'] if Path(r['source']).name == 'PlrBattery.cpp']
        self.recipe = local_file(self.unit['recipe'])
        require(self.recipe.is_relative_to(self.directory) and sha(self.recipe) == self.unit['record_sha256'] and
                Path(self.unit['source']).resolve() == ROOT/'port-full74/device/package/PlrBattery.cpp' and
                sha(Path(self.unit['source'])) == self.unit['sha256'], 'stale XNU compile record')
        args = self.unit['args']
        require(Path(args[0]).resolve() == self.compiler('clang') and
                args.count('-o') == args.count('-c') == args.count(self.unit['source']) == 1 and
                '--target=arm64e-apple-ios18.6.0' in args and not any(s.startswith(
                    ('-M', '@', '-load', '-plugin', '-fplugin', '-save-temps', '-dependency-file',
                     '-serialize-diagnostics')) for s in args), 'unexpected C++ recipe')
        self.listfile = self.directory / 'link.filelist'
        self.flags = shlex.split((self.directory / '.LDFLAGS').read_text().strip('\0\r\n '))
        record, = self.directory.glob('*.link/*.linkarchives')
        self.archives = shlex.split(record.read_text().strip('\0\r\n '))
        require(Path(self.flags[0]).resolve() == self.compiler('clang++') and self.flags[-1] == '-lcc_kext'
                and '-Wl,-static' in self.flags and 'arm64e-apple-ios18.6' in self.flags and
                any(s.endswith('/libPlrTouch.a') for s in self.archives) and
                not any('dynamic_lookup' in s or 'undefined' in s or s == '-o' or s.startswith('@')
                        for s in self.flags + self.archives), 'unexpected link flags')
        self.trailing = ['lastkerneldataconst.o', 'lastkernelconstructor.o', 'nonlto.o', 'version.o']
        for name in self.listfile.read_text().splitlines() + self.trailing:
            local_file(self.directory / name)
        self.all_symbols = names(self.kernel, '-j')
        self.external = names(self.kernel, '-gj')

    @staticmethod
    def compiler(name):
        return Path(subprocess.check_output(['xcrun', '-f', name], text=True).strip()).resolve()

    def verify(self):
        require(sha(self.kernel) == self.native['sha256'] and
                self.record['archive'] == self.native['archives']['PlrTouch']['sha256'] ==
                sha(self.folder / 'libPlrTouch.a') and sha(self.built) == self.collection['sha256'],
                'kernel/archive changed or mixed with another build')

    def run(self, args, cwd):
        policy = ('(version 1)(allow default)(deny network*)(deny file-write*)'
                  '(allow file-write* (subpath '+json.dumps(str(self.temp))+') (literal "/dev/null"))')
        return subprocess.run(['/usr/bin/sandbox-exec', '-p', policy, *args], cwd=cwd, text=True,
                              stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=120,
                              env=dict(os.environ, TMPDIR=str(self.temp), LC_ALL='C',
                                       CLANG_MODULE_CACHE_PATH=str(self.temp / 'modules')))

    def link(self, tag, obj=None):
        dest = self.temp / (tag + '.macho')
        args = [*self.flags[:-1], '-Wl,-filelist,'+str(self.listfile), *self.trailing,
                *([obj] if obj else []), '-o', dest, self.flags[-1], *self.archives]
        result = self.run(args, self.directory)
        unresolved = sorted(set(re.findall(r'^\s*"([^"]+)", referenced from:', result.stdout, re.M)))
        if result.returncode:
            require(obj and unresolved and 'Undefined symbols for architecture arm64e' in result.stdout,
                    f'{tag}: unexpected linker failure')
            return dict(linked=False, unresolved=unresolved)
        require(not names(dest, '-uj'), f'{tag}: unresolved output')
        final = names(dest, '-j')
        if obj:
            functions = {s.split()[-1] for s in subprocess.check_output(['nm', '-g', obj], text=True).splitlines()
                         if ' T ' in s}
            require(functions and functions <= final, 'new functions absent from link')
            return dict(linked=True, unresolved=[])
        raw, target = dest.read_bytes(), self.kernel.read_bytes()
        require(len(raw) == len(target) and final == self.all_symbols, 'different baseline layout or symbols')
        seg, = [cmd for kind, cmd in commands(raw)
                if kind == 0x19 and cstring(cmd, 8) == '__TEXT_EXEC']
        start, size = unpack('QQ', seg, 40)
        require(start+size <= len(raw) and size % 4 == 0, 'bad text section')
        a = memoryview(raw)[start:start+size].cast('I')
        b = memoryview(target)[start:start+size].cast('I')
        delta = sum(x != y for x, y in zip(a, b))
        require(delta == self.native['native_integrity']['static_if_sites_prepatched'],
                'unexpected baseline instruction difference')
        return dict(linked=True, bytes=len(raw), unique_symbol_names=len(final), undefined=[],
                    text_exec_different_words=delta, identical_file=raw == target)

    def compile(self, tag, src, includes):
        obj = self.temp / (tag+'.o')
        args = self.unit['args'].copy()
        args[args.index(self.unit['source'])] = str(src)
        args[args.index('-o')+1] = str(obj)
        args += ['-mgeneral-regs-only'] + ['-I'+str(folder) for folder in includes]
        proc = self.run(args, self.recipe.parent)
        if proc.returncode:
            missing = re.search(r"fatal error: '([\w./+-]+)' file not found", proc.stdout)
            require(missing and not obj.exists(), f'{tag}: unexpected compiler error')
            return dict(compiled=False, first_missing_header=missing[1])
        needs = names(obj, '-uj')
        weak = [s.split()[-1] for s in subprocess.check_output(['nm', '-m', obj], text=True).splitlines()
                if '(undefined) weak external ' in s]
        return dict(compiled=True, warnings=proc.stdout.count('warning:'), imports=len(needs),
                    local_not_external=sorted((needs-self.external) & self.all_symbols),
                    absent_from_kernel=sorted(needs-self.all_symbols), weak=sorted(weak),
                    **self.link(tag, obj))


def probe(sources, temp, apple, tokens):
    roots = {tag: source_tree(tag, sources, temp) for tag in PINS}
    roots['xigua'] /= 'kernel/modem'
    roots['fuxi'] /= 'drivers/QcomBaseband'
    qcom = [roots['qcom'] / 'baseband', roots['qcom'] / 'ipa']
    target = Target(temp)
    donor = IMAGES / 'kernelcache.decompressed'
    require(sha(donor) == '6a90ce97f3b8927c69235a0cf01b0d01a16f36b30dcc15fcf5a0f2d695df1c9d', 'wrong donor kernel')
    results = dict(native_sha256=target.native['sha256'], archive_sha256=target.record['archive'],
                   collection_sha256=target.collection['sha256'], donor_fileset=fileset(donor),
                   target_fileset=fileset(target.built), baseline=target.link('baseline'))
    variants = {}
    for tag in ('qcom', 'fuxi'):
        folder = roots[tag] / 'baseband'
        variants[tag] = target.compile(tag, folder/'coachz_baseband.cpp', [folder, roots[tag]/'ipa'])
        variants[tag].update(compare_header(folder/'coachz_bb_channels.h', apple, tokens))
        variants[tag]['send_callback_return'] = re.search(
            r'coachz_baseband_configure\((int|void) \(\*send\)', (folder/'QcomBaseband.h').read_text())[1]
    wds = {}
    for tag in ('sdx', 'xigua'):
        folder, owner = roots[tag]/'wds-bridge/baseband', roots[tag]/'owner'
        wds[tag] = {p.name: sha(p) for p in folder.iterdir() if p.is_file()}
        src = folder/'coachz_baseband.cpp'
        variants[tag] = target.compile(tag, src, [folder, owner])
        variants[tag+'_qcom_headers'] = target.compile(tag+'_qcom_headers', src, [folder, owner, *qcom])
        variants[tag+'_owner'] = target.compile(tag+'_owner', owner/'XiguaMpssBoot.cpp', [owner, folder, *qcom])
    variants['pong_qcom_headers'] = target.compile('pong', roots['pong']/'PongBasebandService.cpp',
                                                   [roots['pong'], *qcom])
    require(wds['sdx'].keys() == wds['xigua'].keys() and len(wds['sdx']) == 27, 'unexpected WDS bridge files')
    target.verify()
    different = sorted(k for k, digest in wds['sdx'].items() if wds['xigua'][k] != digest)
    results.update(wds_identical_files=len(wds['sdx'])-len(different), wds_different_files=different, variants=variants)
    return results


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument('--sources', type=Path, default=SCRATCH/'sources', help='five local GitHub source tarballs')
    cli.add_argument('--apple-only', action='store_true', help='only read D74 OS and SystemOS')
    cli.add_argument('--require-link', action='store_true', help='fail unless a bridge actually links')
    args = cli.parse_args()
    if args.apple_only and args.require_link:
        cli.error('--require-link needs the kernel tests')
    os.umask(0o077)
    apple, tokens = apple_abi()
    report = dict(apple=apple, hardware_status='unverified', boot_image_modified=False)
    if not args.apple_only:
        SCRATCH.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=SCRATCH, prefix='isolated-') as tmp:
            report['kernel'] = probe(args.sources, Path(tmp), apple, tokens)
        report['linked_bridges'] = [key for key, row in report['kernel']['variants'].items()
                                    if not key.endswith('_owner') and row.get('linked')]
    print(json.dumps(report, indent=2, sort_keys=True))
    return int(args.require_link and not report['linked_bridges'])


if __name__ == '__main__':
    raise SystemExit(main())
