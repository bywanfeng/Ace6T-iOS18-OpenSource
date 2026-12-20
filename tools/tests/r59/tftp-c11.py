# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Read named C11 files in memory. No mount, tree traversal or general-purpose file reader."""
from hashlib import sha256
from struct import unpack_from

from plr_c11_memory import IMAGES, check

OEM = '/rfs/readonly/firmware/image/modem_oem/qdsp6_oemsw.mbn'
PD = '/sw/core/debugtools/pd_mon/oem_process'
DIGEST = 'af36342ddec314e091f5040e1d432dc2cff5d313ec5b4e6985db641c2d773a0c'


def pd_tree(blob):
    check(len(blob) == 84432 and sha256(blob).hexdigest() ==
          '345da48ccd1e21e19660ed034a377cd951660c95c710c576e2bdc8009b462ecf', 'C11 modem_dtb.b01')
    found = []
    for base, size in ((0, 79216), (79216, 5216)):
        magic, total, cursor, names, _, version, _, _, ns, tree = unpack_from('>10I', blob, base)
        check(magic == 0xd00dfeed and total == size and version == 17 and
              40 <= cursor < cursor + tree <= names < names + ns <= total, 'FDT tables')
        cursor += base
        end = cursor + tree
        names += base
        stack = []
        while cursor + 4 <= end:
            op, = unpack_from('>I', blob, cursor)
            cursor += 4
            if op == 1:
                stop = blob.index(0, cursor, end)
                stack.append(blob[cursor:stop].decode('ascii'))
                cursor = (stop + 4) & ~3
            elif op == 2:
                check(stack, 'unmatched FDT end node')
                stack.pop()
            elif op == 3:
                check(stack and cursor + 8 <= end, 'FDT property')
                n, key = unpack_from('>2I', blob, cursor)
                cursor += 8
                check(cursor + n <= end and key < ns, 'FDT property length')
                key += names
                name = blob[key:blob.index(0, key, names + ns)]
                if name == b'pd_binary_remote_path':
                    found.append((base, '/'.join(stack), blob[cursor:cursor + n]))
                cursor = (cursor + n + 3) & ~3
            elif op == 9:
                check(not stack and cursor == end, 'FDT trailer')
                break
            else:
                check(op == 4, 'FDT token')
        else:
            raise ValueError('missing FDT end')
    check(found == [(0, PD, OEM.encode() + bytes(1))], 'unexpected C11 process path')


def inspect(image):
    check((len(image), sha256(image).hexdigest()) == IMAGES['modem'], 'stock C11 modem only')
    check(unpack_from('<HBHBH', image, 11) == (4096, 4, 1, 2, 512) and
          unpack_from('<H', image, 22)[0] == 88 and image[54:62] == b'FAT16   ', 'FAT16 geometry')
    root = (1 + 2 * 88) * 4096
    base = root + 512 * 32
    used = set()

    def child(directory, name, folder=False):
        # Use fixed FAT short names from this exact image. Check both FATs and no crossed chains.
        hits = []
        for i in range(0, len(directory), 32):
            row = directory[i:i+32]
            if not row[0]:
                break
            if row[:11] == name and not row[11] & 8 and bool(row[11] & 16) == folder:
                hits.append(unpack_from('<HI', row, 26))
        check(len(hits) == 1, 'missing or ambiguous C11 FAT member')
        cluster, n = hits[0]
        out = bytearray()
        while cluster < 0xfff8:
            pos = base + (cluster - 2) * 16384
            check(2 <= cluster and cluster not in used and pos + 16384 <= len(image), 'FAT chain')
            used.add(cluster)
            out.extend(image[pos:pos + 16384])
            a, = unpack_from('<H', image, 4096 + 2*cluster)
            b, = unpack_from('<H', image, 89*4096 + 2*cluster)
            check(a == b, 'FAT copies differ')
            cluster = a
        if folder:
            check(out and not n, 'FAT directory size')
        else:
            check(len(out) - 16384 < n <= len(out), 'FAT file size')
            del out[n:]
        return out

    top = child(image[root:base], b'IMAGE      ', True)
    pd_tree(child(top, b'MODEM_DTB01'))
    oem = child(child(top, b'MODEM_OE   ', True), b'QDSP6_OEMBN')
    check(len(oem) == 22052248 and sha256(oem).hexdigest() == DIGEST and
          oem[:7] == b'\x7fELF\x01\x01\x01', 'C11 OEM executable')
    marker = b'/readwrite/server_check.txt'
    check(not image.count(b'mcfg.tmp') and image.count(marker) == 5, 'changed C11 write references')
    other = [child(top, name) for name in (b'ADSP    B09', b'ADSP    B17', b'ADSP    B37', b'CDSP    B05')]
    other.append(child(child(top, b'WCN7750    ', True), b'WPSS    B06'))
    check(all(data.count(marker) == 1 for data in other), 'C11 server_check references')
    return oem, dict(bytes=len(oem), sha256=DIGEST, pd=PD, remote_path=OEM,
                     server_check_outside_mpss=5, mcfg_tmp_ascii_hits=0, actual_rrq_observed=False)
