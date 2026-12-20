"""Read only pinned PLR110 C11 OTA inputs. No mount, extraction or firmware output."""
import bz2
from hashlib import sha256
import lzma
from struct import pack_into, unpack_from
import sys
import zipfile


META_HASH = '812d51024a7700fe4d5a3cb93bcf1b334f9c990f15f423fd51f7b1e1cce29807'
IMAGES = {
    'vendor_dlkm': (154722304, 'e08597c48770cb4e7d533b46fc400246529f5f2c7fb185dbf06f04b4231eb333'),
    'modem': (367001600, 'cbb6c6ee8c51302f2bfaa50da73df1af06722d4198a3a71006c79959b8cf68b9'),
}
MODULE_HASH = '860177a8926519b2171b5956605f462ee8bedd45c5454ca6e5fb6ff18c5cc1db'
REGIONS = {
    'dsm_partition_1_mem': (0x84a00000, 0x5100000),
    'dsm_partition_2_mem': (0x89b00000, 0xe80000),
    'mpss_mem': (0x8aa00000, 0xd800000),
    'q6_mpss_dtb_mem': (0x99500000, 0x80000),
    'ipa_fw_mem': (0x99580000, 0x10000),
    'ipa_gsi_mem': (0x99590000, 0xa000),
}
# name, DT target, machine, e_phnum, expected first physical address
LAYOUT = (('modem_dtb', 'q6_mpss_dtb_mem', 40, 3, 0x99500000),
          ('modem', 'mpss_mem', 164, 28, 0x8aa00000),
          ('ipa_fws', 'ipa_gsi_mem', 164, 5, 0))


def check(ok, reason):
    if not ok:
        raise ValueError(reason)


def read_partition(root, name):
    """Only the pre-reviewed C11 full OTA and two named partitions are accepted."""
    sys.path.insert(0, str(root / 'work'))
    try:
        import update_metadata_pb2 as um
    finally:
        sys.path.pop(0)
    expected_size, digest = IMAGES[name]
    path = root / 'packages/PLR110_17.0.1.200_CN01_C11.zip'
    with zipfile.ZipFile(path) as archive, path.open('rb') as f:
        entry = archive.getinfo('payload.bin')
        check(entry.compress_type == zipfile.ZIP_STORED, 'payload is not stored')
        f.seek(entry.header_offset + 26)
        f.seek(sum(unpack_from('<HH', f.read(4))), 1)
        end = f.tell() + entry.file_size
        header = f.read(24)
        magic, version, size, sig = unpack_from('>4sQQI', header)
        check(magic == b'CrAU' and version == 2 and size == 326206 and sig < 8192, 'payload header')
        meta = f.read(size)
        check(sha256(header + meta).hexdigest() == META_HASH, 'C11 metadata hash')
        manifest = um.DeltaArchiveManifest.FromString(meta)
        check(manifest.block_size == 4096, 'C11 block size')
        p, = [p for p in manifest.partitions if p.partition_name == name]
        check(p.new_partition_info.size == expected_size and
              p.new_partition_info.hash.hex() == digest, 'C11 image pin')
        start = f.tell() + sig
        out = bytearray()
        for op in p.operations:
            check(start + op.data_offset + op.data_length <= end, 'operation outside payload')
            f.seek(start + op.data_offset)
            data = f.read(op.data_length)
            check(len(data) == op.data_length and (not data or
                  sha256(data).digest() == op.data_sha256_hash), 'operation hash')
            n = 0
            for part in op.dst_extents:
                check(part.start_block * 4096 == len(out) + n, 'noncontiguous operation')
                n += part.num_blocks * 4096
            check(0 < n <= expected_size - len(out), 'operation extent')
            if op.type == um.InstallOperation.REPLACE_XZ:
                data = lzma.decompress(data)
            elif op.type == um.InstallOperation.REPLACE_BZ:
                data = bz2.decompress(data)
            elif op.type == um.InstallOperation.ZERO:
                data = bytes(n)
            else:
                check(op.type == um.InstallOperation.REPLACE, 'unsupported operation')
            check(len(data) == n, 'operation length')
            out.extend(data)
        check(len(out) == expected_size and sha256(out).hexdigest() == digest, 'image hash')
        return out


def vendor_module(fs):
    """Small ext4 reader for the verified C11 image and this one fixed file only."""
    def word(offset, fmt='I'):
        return unpack_from('<' + fmt, fs, offset)[0]

    check((word(1080, 'H'), word(1048), word(1064), word(1112, 'H'), word(1278, 'H')) ==
          (0xef53, 2, 256, 256, 0), 'unexpected ext4 geometry')

    def inode(number):
        group, index = divmod(number - 1, 256)
        at = word(4096 + 32 * group + 8) * 4096 + index * 256
        size = word(at + 4)
        magic, count, max_count, depth = unpack_from('<4H', fs, at + 40)
        check(magic == 0xf30a and count <= max_count <= 4 and depth == 0, 'extent tree')
        data = bytearray()
        for j in range(count):
            logical, n, high, low = unpack_from('<IHHI', fs, at + 52 + 12 * j)
            check(logical * 4096 == len(data) and not high and 0 < n < 32768
                  and (low + n) * 4096 <= len(fs), 'extent range')
            data.extend(fs[low * 4096:(low + n) * 4096])
        check(0 < size <= len(data), 'inode size')
        return data[:size]

    number = 2
    for key in (b'lib', b'modules', b'qcom_q6v5_pas.ko'):
        directory = inode(number)
        hits = []
        cursor = 0
        while cursor < len(directory):
            number, size, length = unpack_from('<IHB', directory, cursor)
            check(8 + length <= size <= 4096 - cursor % 4096 and cursor + size <= len(directory),
                  'directory length')
            if number and directory[cursor + 8:cursor + 8 + length] == key:
                hits.append(number)
            cursor += size
        check(len(hits) == 1, 'unexpected vendor module path')
        number, = hits
    module = bytes(inode(number))
    check(sha256(module).hexdigest() == MODULE_HASH, 'vendor module hash')
    return module


def vendor_descriptor(elf):
    """Resolve the OF entry via its ABS64 relocation, then inspect the LP64 descriptor."""
    check(elf[:7] == b'\x7fELF\x02\x01\x01' and unpack_from('<HH', elf, 16) == (1, 183), 'ELF64 REL')
    start, = unpack_from('<Q', elf, 40)
    width, count, strings = unpack_from('<HHH', elf, 58)
    check(width == 64 and start + width * count <= len(elf), 'ELF sections')
    sections = [unpack_from('<IIQQQQIIQQ', elf, start + i * width) for i in range(count)]

    def section(i):
        off, n = sections[i][4:6]
        check(off + n <= len(elf), 'truncated section')
        return elf[off:off + n]

    def cstr(buf, off):
        return buf[off:buf.index(b'\0', off)]

    labels = section(strings)
    index = {cstr(labels, s[0]): i for i, s in enumerate(sections)}
    ro = index[b'.rodata']
    rel = index[b'.rela.rodata']
    sym = index[b'.symtab']
    check(sections[rel][6:8] == (sym, ro) and sections[rel][9] == sections[sym][9] == 24,
          'ELF relocation target')
    names = section(sections[sym][6])
    symbols = section(sym)
    rows = [unpack_from('<IBBHQQ', symbols, i) for i in range(0, len(symbols), 24)]
    named = {cstr(names, s[0]): s[3:] for s in rows if s[0]}
    table, at, size = named[b'__mod_of__adsp_of_match_device_table']
    desc, base, length = named[b'alor_mpss_resource']
    check(table == desc == ro and size % 200 == 0 and length == 120, 'OF table shape')
    data = section(ro)
    # Linux of_device_id has name[32], type[32], compatible[128], data pointer.
    slot, = [i + 192 for i in range(at, at + size, 200)
             if cstr(data, i + 64) == b'qcom,alor-modem-pas']
    refs = {}
    relocs = section(rel)
    for off in range(0, len(relocs), 24):
        address, info, addend = unpack_from('<QQq', relocs, off)
        symbol = rows[info >> 32]
        if info & 0xffffffff == 257 and symbol[3] == ro:  # R_AARCH64_ABS64
            refs[address] = symbol[4] + addend
    check(refs[slot] == base and cstr(data, refs[base + 8]) == b'modem.mdt'
          and cstr(data, refs[base + 16]) == b'modem_dtb.mdt', 'modem descriptor linkage')
    result = decode_resource(data[base:base + length])
    # Static call-site evidence, not an execution trace. Shared functions also serve other SoCs.
    calls = {'adsp_load': [], 'adsp_start': []}
    keep = {b'qcom_q6v5_prepare', b'qcom_scm_assign_mem', b'qcom_scm_pas_auth_and_reset',
            b'qcom_mdt_pas_init', b'qcom_mdt_load_no_init', b'qcom_q6v5_wait_for_start'}
    for i, s in enumerate(sections):
        if s[1] != 4 or s[6] != sym or s[9] != 24:  # SHT_RELA
            continue
        relocs = section(i)
        for off in range(0, len(relocs), 24):
            addr, info, _ = unpack_from('<QQq', relocs, off)
            if info & 0xffffffff != 283:  # R_AARCH64_CALL26
                continue
            target = cstr(names, rows[info >> 32][0])
            if target in keep:
                for owner in calls:
                    text, entry, n = named[owner.encode()]
                    if s[7] == text and entry <= addr < entry + n:
                        calls[owner].append((addr, target.decode()))
    sequence = {k: [fn for _, fn in sorted(v)] for k, v in calls.items()}
    mdt = ['qcom_mdt_pas_init', 'qcom_mdt_load_no_init']
    auth = ['qcom_scm_pas_auth_and_reset']
    check(sequence['adsp_load'] == 2 * mdt and sequence['adsp_start'] ==
          ['qcom_q6v5_prepare', 'qcom_scm_assign_mem'] + 2 * auth + mdt + auth +
          ['qcom_q6v5_wait_for_start'], 'vendor module call-site order')
    result['static_call_sites'] = sequence
    return result


def decode_resource(raw):
    check(len(raw) == 120, 'adsp_data width')
    crash, = unpack_from('<I', raw)
    pas, dtb = unpack_from('<II', raw, 36)
    first, count, shared, vmid, low_dma = unpack_from('<IIB3xIB', raw, 96)
    check(unpack_from('<QI', raw, 24) == (0, 0) and unpack_from('<I', raw, 44)[0] == 0,
          'unexpected q6 subdevice or lite firmware')
    check((crash, pas, dtb, first, count, shared, vmid, low_dma) == (421, 4, 38, 3, 1, 0, 15, 1),
          'unexpected C11 alor_mpss_resource')
    return dict(crash_smem=crash, pas=pas, dtb_pas=dtb, assign_index=first,
                assign_count=count, shared=bool(shared), vmid=vmid, dma_bits=32)


def firmware_files(image):
    """Read FAT16 short names for only the three stock split firmware families."""
    check(unpack_from('<HBHBH', image, 11) == (4096, 4, 1, 2, 512)
          and unpack_from('<H', image, 22)[0] == 88 and image[54:62] == b'FAT16   ', 'FAT16 geometry')
    root = (1 + 2 * 88) * 4096
    base = root + 512 * 32
    granule = 16384

    def chain(cluster, n=None):
        seen = set()
        data = bytearray()
        while cluster < 0xfff8:
            start = base + (cluster - 2) * granule
            check(cluster >= 2 and cluster not in seen and start + granule <= len(image), 'FAT chain')
            seen.add(cluster)
            data.extend(image[start:start + granule])
            cluster, = unpack_from('<H', image, 4096 + 2 * cluster)
        if n is not None:
            check(len(data) - granule < n <= len(data), 'FAT size')
            del data[n:]
        return data

    def entries(blob):
        for i in range(0, len(blob), 32):
            if blob[i] == 0:
                break
            if blob[i] != 0xe5 and not blob[i + 11] & 8:
                yield (bytes(blob[i:i + 8]).rstrip(), bytes(blob[i + 8:i + 11]).rstrip(),
                       blob[i + 11], *unpack_from('<HI', blob, i + 26))

    number, = [c for name, _, flag, c, _ in entries(image[root:base]) if name == b'IMAGE' and flag & 16]
    files = {}
    # modem_dtb has a nine-character stem. Its verified FAT short name is MODEM_DT.
    wanted = {key.upper().encode()[:8]: key for key, *_ in LAYOUT}
    for name, suffix, flags, first, size in entries(chain(number)):
        if name not in wanted or flags & 16 or not (suffix == b'MDT' or
                                                   (suffix[:1] == b'B' and suffix[1:].isdigit())):
            continue
        key = wanted[name] + '.' + suffix.decode().lower()
        check(key not in files and 0 < size <= 64 << 20, 'unexpected FAT member')
        files[key] = chain(first, size)
    return files


def inspect_mdt(name, files, limit):
    """Validate the raw split MDT, PT_LOAD spans and the zero-only tail independently."""
    _, _, machine, count, expected_base = next(spec for spec in LAYOUT if spec[0] == name)
    key = name + '.mdt'
    blob = files[key]
    head = 52 + count * 32
    check(len(blob) >= head and blob[:7] == b'\x7fELF\x01\x01\x01' and
          unpack_from('<H', blob, 18)[0] == machine and unpack_from('<I', blob, 28)[0] == 52
          and unpack_from('<HHH', blob, 40) == (52, 32, count), 'split ELF32 header')
    rows = [unpack_from('<8I', blob, 52 + 32 * i) for i in range(count)]
    check(rows[0][0] == rows[-1][0] == 0 and rows[0][4] == head and rows[0][6] == 0x07000000
          and rows[-1][6] == 0x02000000 and head + rows[-1][4] == len(blob)
          and blob[:head] == files[name + '.b00'] and blob[head:] == files[f'{name}.b{count-1:02}'],
          'split MDT and hash segment differ')
    payload = {key: blob}
    top = stored = memory = 0
    for i, (kind, _, _, addr, n, span, flags, _) in enumerate(rows[1:-1], 1):
        check(kind == 1 and flags & 0x0f000000 == 0x08000000 and span > 0 and n <= span,
              'invalid relocatable PT_LOAD')
        offset = addr - expected_base
        check((i != 1 or offset == 0) and offset >= top and span <= limit - offset
              and span <= (1 << 32) - addr, 'PT_LOAD overlap or outside selected range')
        member = f'{name}.b{i:02}'
        if n:
            check(member in files and len(files[member]) == n, 'missing or truncated file segment')
            payload[member] = files[member]
        else:
            check(member not in files and name == 'modem' and i == 26 and span == 4096,
                  'unexpected zero-only segment')
        top = offset + span
        memory += span
        stored += n
    rounded = (top + 4095) & ~4095
    check(rounded <= limit, 'page-rounded image outside selected range')
    if name == 'modem':
        check(top == 0xd800000 and not rows[26][4], 'C11 last page')
    return payload, dict(metadata=len(blob), file_bytes=stored, zero_fill=memory - stored,
                         holes=top - memory, span=top, page_span=rounded, spare=limit - rounded)


# Host-only experiment. One independent byte buffer, never a PLR18USB volume or a DMA address.
BUNDLE_BYTES = 66043904
BUNDLE_HASH = 'c0ad076a45bd7ed676786ce3c7ee4b4ee948b33403e0bb07d1bc61c283629097'
NAMES = tuple(key + suffix for key, _, _, n, _ in LAYOUT
              for suffix in ['.mdt'] + [f'.b{i:02}' for i in range(1, n - 1)
                                        if not (key == 'modem' and i == 26)])


def make_bundle(files):
    members, reports = {}, {}
    for name, region, _, count, _ in LAYOUT:
        usable, reports[name] = inspect_mdt(name, files, REGIONS[region][1])
        members.update(usable)
        check({k for k in files if k.startswith(name + '.')} ==
              set(usable) | {name + '.b00', f'{name}.b{count-1:02}'}, 'extra stock file')
    check(tuple(members) == NAMES and len(members) == 32, 'unexpected bundle membership')
    data = bytearray(4096)
    for i, (key, chunk) in enumerate(members.items()):
        data.extend(bytes(-len(data) % 16))
        pack_into('<16sQQ32s', data, 64 + 64 * i, key.encode(), len(data), len(chunk),
                  sha256(chunk).digest())
        data.extend(chunk)
    used = len(data)
    data.extend(bytes(-used % 16384))
    pack_into('<8sIIQQ32s', data, 0, b'PLR58OFF', 1, len(members), used, len(data),
              bytes.fromhex(IMAGES['modem'][1]))
    return data, reports


def validate_bundle(data):
    check(len(data) == BUNDLE_BYTES, 'offline bundle length')
    tag, version, count, used, aligned, source = unpack_from('<8sIIQQ32s', data)
    check((tag, version, count, aligned, source) ==
          (b'PLR58OFF', 1, len(NAMES), len(data), bytes.fromhex(IMAGES['modem'][1]))
          and 4096 <= used <= aligned and not any(data[64 + 64 * count:4096]), 'bundle header')
    cursor = 4096
    raw = 0
    view = memoryview(data)
    for i, key in enumerate(NAMES):
        name, pos, size, chunk_hash = unpack_from('<16sQQ32s', data, 64 + i * 64)
        check(name == key.encode().ljust(16, b'\0') and pos == (cursor + 15) & ~15
              and 0 < size <= used - pos and not any(view[cursor:pos]), 'bundle member')
        check(sha256(view[pos:pos + size]).digest() == chunk_hash, 'bundle member digest')
        cursor = pos + size
        raw += size
    check(cursor == used and not any(view[cursor:]), 'bundle padding')
    check(sha256(data).hexdigest() == BUNDLE_HASH, 'bundle pin')
    return dict(member_count=count, member_bytes=raw, used_bytes=used, aligned_bytes=aligned,
                sha256=BUNDLE_HASH, blocks_1MiB=(aligned + 1048575) // 1048576)


def c11_audit(root):
    module = vendor_module(read_partition(root, 'vendor_dlkm'))
    vendor = vendor_descriptor(module)
    files = firmware_files(read_partition(root, 'modem'))
    bundle, reports = make_bundle(files)
    return dict(partition_hashes={k: h for k, (_, h) in IMAGES.items()}, module_sha256=MODULE_HASH,
                vendor=vendor, images=reports, offline_bundle=validate_bundle(bundle))
