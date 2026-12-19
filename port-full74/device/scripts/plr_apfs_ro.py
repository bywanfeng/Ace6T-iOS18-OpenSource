#!/usr/bin/env python3
"""Minimal read-only pure-Python APFS reader (no mounting, no writes)."""
import ctypes
import hashlib
import os
import struct
import zlib

OBJ_TYPE_MASK = 0xFFFF
OBJ_STORAGETYPE_MASK = 0xC0000000
OBJECT_TYPE_NX_SUPERBLOCK = 0x0001
OBJECT_TYPE_BTREE = 0x0002
OBJECT_TYPE_BTREE_NODE = 0x0003
OBJECT_TYPE_OMAP = 0x000B
OBJECT_TYPE_CHECKPOINT_MAP = 0x000C
OBJECT_TYPE_FS = 0x000D

BTNODE_ROOT = 0x0001
BTNODE_LEAF = 0x0002
BTNODE_FIXED_KV_SIZE = 0x0004

APFS_TYPE_INODE = 3
APFS_TYPE_XATTR = 4
APFS_TYPE_SIBLING_LINK = 5
APFS_TYPE_FILE_EXTENT = 8
APFS_TYPE_DIR_REC = 9

OBJ_ID_MASK = 0x0FFFFFFFFFFFFFFF
OBJ_TYPE_SHIFT = 60

UF_COMPRESSED = 0x00000020
XATTR_DATA_STREAM = 0x00000001
XATTR_DATA_EMBEDDED = 0x00000002

# macOS libcompression for LZFSE (type 11/12) / LZVN (type 7/8)
_libcomp = None
def _get_libcomp():
    global _libcomp
    if _libcomp is None:
        _libcomp = ctypes.CDLL("/usr/lib/libcompression.dylib")
        _libcomp.compression_decode_buffer.argtypes = [
            ctypes.c_char_p, ctypes.c_size_t,
            ctypes.c_char_p, ctypes.c_size_t,
            ctypes.c_void_p, ctypes.c_int,
        ]
        _libcomp.compression_decode_buffer.restype = ctypes.c_size_t
    return _libcomp

COMPRESSION_LZ4 = 0x100
COMPRESSION_ZLIB = 0x205
COMPRESSION_LZMA = 0x306
COMPRESSION_LZ4_RAW = 0x101
COMPRESSION_LZFSE = 0x801
COMPRESSION_LZVN = 0x900


def fletcher64_ok(b):
    if len(b) < 16:
        return False
    n = (len(b) - 8) // 4
    s1 = s2 = 0
    for w in struct.unpack_from(f"<{n}I", b, 8):
        s1 = (s1 + w) % 0xFFFFFFFF
        s2 = (s2 + s1) % 0xFFFFFFFF
    lo = 0xFFFFFFFF - (s1 + s2) % 0xFFFFFFFF
    hi = 0xFFFFFFFF - (s1 + lo) % 0xFFFFFFFF
    return b[:8] == struct.pack("<II", lo, hi)


def _decode_chunk(raw, algo, expected_len):
    if algo == "zlib":
        if raw and (raw[0] & 0x0F) == 0x0F:
            # Uncompressed literal marker (0x0F / 0xFF) in decmpfs zlib stream
            return raw[1:]
        return zlib.decompress(raw)
    lc = _get_libcomp()
    alg_id = {"lzfse": COMPRESSION_LZFSE, "lzvn": COMPRESSION_LZVN, "lz4": COMPRESSION_LZ4}.get(algo)
    if alg_id is None:
        raise ValueError(f"Unsupported compression algo: {algo}")
    dst = ctypes.create_string_buffer(max(expected_len, 1))
    out_n = lc.compression_decode_buffer(dst, len(dst), raw, len(raw), None, alg_id)
    if out_n == 0 and expected_len > 0:
        raise RuntimeError(f"libcompression decode failed algo={algo} in={len(raw)} exp={expected_len}")
    return dst.raw[:out_n]


class APFSVolume:
    def __init__(self, path):
        self.path = path
        self.fd = open(path, "rb")
        self.bs = 4096
        b0 = self._raw(0)
        assert b0[32:36] == b"NXSB", f"Not NXSB: {b0[32:36]}"
        self.bs = struct.unpack_from("<I", b0, 36)[0]
        assert self.bs == 4096
        desc_blocks = struct.unpack_from("<I", b0, 104)[0]
        desc_base = struct.unpack_from("<Q", b0, 112)[0]
        best = None
        for i in range(desc_blocks):
            blk = self._raw(desc_base + i)
            if blk[32:36] == b"NXSB" and fletcher64_ok(blk):
                xid = struct.unpack_from("<Q", blk, 16)[0]
                if best is None or xid > best[0]:
                    best = (xid, blk)
        assert best is not None, "No valid NXSB in checkpoint area"
        self.xid, self.nxsb = best
        nx_omap_paddr = struct.unpack_from("<Q", self.nxsb, 160)[0]
        nx_omap = self._raw(nx_omap_paddr)
        nx_omap_tree_paddr = struct.unpack_from("<Q", nx_omap, 48)[0]
        vol_oids = [v for v in struct.unpack_from("<100Q", self.nxsb, 184) if v]
        assert vol_oids, "No volume OIDs"
        self.vol_oid = vol_oids[0]
        apsb_paddr = self._omap_lookup(nx_omap_tree_paddr, self.vol_oid, self.xid)
        self.apsb = self._raw(apsb_paddr)
        assert self.apsb[32:36] == b"APSB", f"Not APSB: {self.apsb[32:36]}"
        self.name = self.apsb[704:960].split(b"\0", 1)[0].decode("utf-8", "replace")
        vol_omap_paddr = struct.unpack_from("<Q", self.apsb, 128)[0]
        vol_omap = self._raw(vol_omap_paddr)
        self.vol_omap_tree_paddr = struct.unpack_from("<Q", vol_omap, 48)[0]
        self.fs_root_oid = struct.unpack_from("<Q", self.apsb, 136)[0]
        self.fs_root_paddr = self._omap_lookup(self.vol_omap_tree_paddr, self.fs_root_oid, self.xid)
        self.fext_tree_paddr = struct.unpack_from("<Q", self.apsb, 1032)[0]
        self._node_cache = {}
        self._omap_cache = {}
        self.root_ino = 2

    def close(self):
        self.fd.close()

    def _raw(self, paddr):
        self.fd.seek(paddr * self.bs)
        data = self.fd.read(self.bs)
        assert len(data) == self.bs, f"Short read at block {paddr}"
        return data

    def _btree_entries(self, node):
        flags, level, nkeys = struct.unpack_from("<HHI", node, 32)
        toc_off, toc_len = struct.unpack_from("<HH", node, 40)
        fixed = bool(flags & BTNODE_FIXED_KV_SIZE)
        is_leaf = bool(flags & BTNODE_LEAF)
        is_root = bool(flags & BTNODE_ROOT)
        kv_base = 56 + toc_off + toc_len
        val_end = self.bs - (40 if is_root else 0)
        out = []
        if fixed:
            for i in range(nkeys):
                ko, vo = struct.unpack_from("<HH", node, 56 + toc_off + i * 4)
                # For fixed KV, lengths come from btinfo; callers slice known sizes
                out.append((node[kv_base + ko:], node[:val_end - vo]))
        else:
            for i in range(nkeys):
                ko, kl, vo, vl = struct.unpack_from("<HHHH", node, 56 + toc_off + i * 8)
                k = node[kv_base + ko : kv_base + ko + kl]
                v = node[val_end - vo : val_end - vo + vl]
                out.append((k, v))
        return is_leaf, level, fixed, kv_base, val_end, nkeys, toc_off, out

    def _omap_lookup(self, root_paddr, target_oid, max_xid):
        key_c = (root_paddr, target_oid, max_xid)
        # walk B-tree with fixed 16-byte key (oid, xid) and 16-byte val (flags, size, paddr) on leaf or 8-byte paddr on internal
        paddr = root_paddr
        while True:
            node = self._raw(paddr)
            flags, level, nkeys = struct.unpack_from("<HHI", node, 32)
            toc_off, toc_len = struct.unpack_from("<HH", node, 40)
            is_leaf = bool(flags & BTNODE_LEAF)
            is_root = bool(flags & BTNODE_ROOT)
            kv_base = 56 + toc_off + toc_len
            val_end = self.bs - (40 if is_root else 0)
            # Binary search for largest key <= (target_oid, max_xid)
            lo, hi, best_i = 0, nkeys - 1, -1
            while lo <= hi:
                mid = (lo + hi) // 2
                ko, vo = struct.unpack_from("<HH", node, 56 + toc_off + mid * 4)
                oid, xid = struct.unpack_from("<QQ", node, kv_base + ko)
                if (oid, xid) <= (target_oid, max_xid):
                    best_i = mid
                    lo = mid + 1
                else:
                    hi = mid - 1
            if best_i < 0:
                raise KeyError(f"OID {target_oid} not found in omap")
            ko, vo = struct.unpack_from("<HH", node, 56 + toc_off + best_i * 4)
            koid, kxid = struct.unpack_from("<QQ", node, kv_base + ko)
            if is_leaf:
                if koid != target_oid:
                    raise KeyError(f"OID {target_oid} not found in omap leaf (got {koid})")
                _flags, _sz, vpaddr = struct.unpack_from("<IIQ", node, val_end - vo)
                return vpaddr
            else:
                paddr = struct.unpack_from("<Q", node, val_end - vo)[0]

    def _fs_node(self, paddr):
        n = self._node_cache.get(paddr)
        if n is None:
            n = self._raw(paddr)
            if len(self._node_cache) > 8192:
                self._node_cache.clear()
            self._node_cache[paddr] = n
        return n

    def _fs_omap(self, oid):
        p = self._omap_cache.get(oid)
        if p is None:
            p = self._omap_lookup(self.vol_omap_tree_paddr, oid, self.xid)
            if len(self._omap_cache) > 8192:
                self._omap_cache.clear()
            self._omap_cache[oid] = p
        return p

    def _fs_iter_oid(self, target_oid, want_type=None):
        """Yield (k, v) for all keys in fs_root_tree with obj_id == target_oid (and optional type)."""
        min_key = target_oid | ((want_type or 0) << OBJ_TYPE_SHIFT)
        max_key = target_oid | (((want_type if want_type is not None else 15)) << OBJ_TYPE_SHIFT)

        def walk(paddr):
            node = self._fs_node(paddr)
            flags, level, nkeys = struct.unpack_from("<HHI", node, 32)
            toc_off, toc_len = struct.unpack_from("<HH", node, 40)
            is_leaf = bool(flags & BTNODE_LEAF)
            is_root = bool(flags & BTNODE_ROOT)
            kv_base = 56 + toc_off + toc_len
            val_end = self.bs - (40 if is_root else 0)
            if is_leaf:
                # binary search lower bound on (obj_id, obj_type)
                lo, hi, start = 0, nkeys - 1, nkeys
                while lo <= hi:
                    mid = (lo + hi) // 2
                    ko, kl, vo, vl = struct.unpack_from("<HHHH", node, 56 + toc_off + mid * 8)
                    hdr = struct.unpack_from("<Q", node, kv_base + ko)[0]
                    oid = hdr & OBJ_ID_MASK
                    tp = hdr >> OBJ_TYPE_SHIFT
                    if (oid, tp) >= (target_oid, 0 if want_type is None else want_type):
                        start = mid
                        hi = mid - 1
                    else:
                        lo = mid + 1
                for i in range(start, nkeys):
                    ko, kl, vo, vl = struct.unpack_from("<HHHH", node, 56 + toc_off + i * 8)
                    k = node[kv_base + ko : kv_base + ko + kl]
                    hdr = struct.unpack_from("<Q", k, 0)[0]
                    oid = hdr & OBJ_ID_MASK
                    tp = hdr >> OBJ_TYPE_SHIFT
                    if oid > target_oid or (oid == target_oid and want_type is not None and tp > want_type):
                        break
                    if oid == target_oid and (want_type is None or tp == want_type):
                        v = node[val_end - vo : val_end - vo + vl]
                        yield (tp, k, v)
            else:
                # Find first child that could contain (target_oid, want_type or 0)
                lo, hi, start = 0, nkeys - 1, 0
                while lo <= hi:
                    mid = (lo + hi) // 2
                    ko, kl, vo, vl = struct.unpack_from("<HHHH", node, 56 + toc_off + mid * 8)
                    hdr = struct.unpack_from("<Q", node, kv_base + ko)[0]
                    oid = hdr & OBJ_ID_MASK
                    tp = hdr >> OBJ_TYPE_SHIFT
                    if (oid, tp) < (target_oid, 0 if want_type is None else want_type):
                        start = mid
                        lo = mid + 1
                    else:
                        hi = mid - 1
                for i in range(start, nkeys):
                    ko, kl, vo, vl = struct.unpack_from("<HHHH", node, 56 + toc_off + i * 8)
                    hdr = struct.unpack_from("<Q", node, kv_base + ko)[0]
                    oid = hdr & OBJ_ID_MASK
                    tp = hdr >> OBJ_TYPE_SHIFT
                    if oid > target_oid or (oid == target_oid and want_type is not None and tp > want_type):
                        break
                    child_oid = struct.unpack_from("<Q", node, val_end - vo)[0]
                    if flags & 0x10:  # BTNODE_NOHEADER/sealed relative OID
                        child_oid += self.fs_root_oid
                    yield from walk(self._fs_omap(child_oid))

        yield from walk(self.fs_root_paddr)

    def list_dir(self, dir_ino):
        entries = []
        for tp, k, v in self._fs_iter_oid(dir_ino, APFS_TYPE_DIR_REC):
            # j_drec_hashed_key_t: hdr(8), name_len_and_hash(4), name(...)
            if len(k) < 12:
                continue
            nlh = struct.unpack_from("<I", k, 8)[0]
            nlen = nlh & 0x3FF
            name = k[12 : 12 + nlen].rstrip(b"\0").decode("utf-8", "replace")
            file_id, date_added, flags = struct.unpack_from("<QQH", v, 0)
            dtype = flags & 0xF
            entries.append((name, file_id, dtype))
        return entries

    def lookup(self, path):
        parts = [p for p in path.strip("/").split("/") if p]
        ino = self.root_ino
        dtype = 4  # DT_DIR
        for part in parts:
            found = None
            for name, cid, dt in self.list_dir(ino):
                if name == part:
                    found = (cid, dt)
                    break
            if found is None:
                return None
            ino, dtype = found
        return ino, dtype

    def read_inode(self, ino):
        for tp, k, v in self._fs_iter_oid(ino, APFS_TYPE_INODE):
            # j_inode_val_t (92 bytes fixed) + xfields
            parent_id, private_id = struct.unpack_from("<QQ", v, 0)
            bsd_flags = struct.unpack_from("<I", v, 68)[0]
            internal_flags = struct.unpack_from("<Q", v, 56)[0]
            mode = struct.unpack_from("<H", v, 80)[0]
            uncompressed_size = struct.unpack_from("<Q", v, 84)[0]
            # Check xfields for INO_EXT_TYPE_DSTREAM (8)
            size = uncompressed_size
            if len(v) > 96:
                num_ext, used_data = struct.unpack_from("<HH", v, 92)
                xf_pos = 96 + num_ext * 4
                for i in range(num_ext):
                    xt, xflags, xsize = struct.unpack_from("<BBH", v, 96 + i * 4)
                    if xt == 8 and xsize >= 16:  # INO_EXT_TYPE_DSTREAM
                        size = struct.unpack_from("<Q", v, xf_pos)[0]
                    xf_pos += (xsize + 7) & ~7
            return {
                "ino": ino,
                "parent_id": parent_id,
                "private_id": private_id,
                "bsd_flags": bsd_flags,
                "internal_flags": internal_flags,
                "mode": mode,
                "uncompressed_size": uncompressed_size,
                "size": size,
            }
        return None

    def read_xattrs(self, ino):
        out = {}
        for tp, k, v in self._fs_iter_oid(ino, APFS_TYPE_XATTR):
            nlen = struct.unpack_from("<H", k, 8)[0]
            name = k[10 : 10 + nlen].rstrip(b"\0").decode("utf-8", "replace")
            flags, xlen = struct.unpack_from("<HH", v, 0)
            payload = v[4 : 4 + xlen]
            if flags & XATTR_DATA_EMBEDDED:
                out[name] = ("embedded", payload)
            elif flags & XATTR_DATA_STREAM:
                xattr_obj_id = struct.unpack_from("<Q", payload, 0)[0]
                size = struct.unpack_from("<Q", payload, 8)[0]
                out[name] = ("stream", (xattr_obj_id, size))
            else:
                out[name] = ("other", payload)
        return out

    def _iter_fext(self, obj_id):
        if not self.fext_tree_paddr:
            return
        def walk(paddr):
            node = self._fs_node(paddr)
            fl, lv, nk = struct.unpack_from("<HHI", node, 32)
            to, tl = struct.unpack_from("<HH", node, 40)
            kb = 56 + to + tl
            ve = self.bs - (40 if fl & BTNODE_ROOT else 0)
            if fl & BTNODE_LEAF:
                lo, hi, start = 0, nk - 1, nk
                while lo <= hi:
                    mid = (lo + hi) // 2
                    ko, vo = struct.unpack_from("<HH", node, 56 + to + mid * 4)
                    pid, la = struct.unpack_from("<QQ", node, kb + ko)
                    if pid >= obj_id:
                        start = mid
                        hi = mid - 1
                    else:
                        lo = mid + 1
                for i in range(start, nk):
                    ko, vo = struct.unpack_from("<HH", node, 56 + to + i * 4)
                    pid, la = struct.unpack_from("<QQ", node, kb + ko)
                    if pid > obj_id:
                        break
                    if pid == obj_id:
                        lf, pb = struct.unpack_from("<QQ", node, ve - vo)
                        yield (la, lf & 0x00FFFFFFFFFFFFFF, pb)
            else:
                lo, hi, start = 0, nk - 1, 0
                while lo <= hi:
                    mid = (lo + hi) // 2
                    ko, vo = struct.unpack_from("<HH", node, 56 + to + mid * 4)
                    pid, la = struct.unpack_from("<QQ", node, kb + ko)
                    if pid < obj_id:
                        start = mid
                        lo = mid + 1
                    else:
                        hi = mid - 1
                for i in range(start, nk):
                    ko, vo = struct.unpack_from("<HH", node, 56 + to + i * 4)
                    pid, la = struct.unpack_from("<QQ", node, kb + ko)
                    if pid > obj_id:
                        break
                    cp = struct.unpack_from("<Q", node, ve - vo)[0]
                    yield from walk(cp)
        yield from walk(self.fext_tree_paddr)

    def _get_extents(self, obj_id):
        exts = []
        for tp, k, v in self._fs_iter_oid(obj_id, APFS_TYPE_FILE_EXTENT):
            log_addr = struct.unpack_from("<Q", k, 8)[0]
            len_and_flags = struct.unpack_from("<Q", v, 0)[0]
            length = len_and_flags & 0x00FFFFFFFFFFFFFF
            phys_blk = struct.unpack_from("<Q", v, 8)[0]
            exts.append((log_addr, length, phys_blk))
        if not exts and self.fext_tree_paddr:
            exts = list(self._iter_fext(obj_id))
        exts.sort()
        return exts

    def read_extents(self, obj_id, total_size):
        exts = self._get_extents(obj_id)
        buf = bytearray(total_size)
        for log_addr, length, phys_blk in exts:
            if log_addr >= total_size:
                break
            copy_len = min(length, total_size - log_addr)
            if phys_blk == 0:
                continue  # sparse zeros
            self.fd.seek(phys_blk * self.bs)
            data = self.fd.read(copy_len)
            buf[log_addr : log_addr + len(data)] = data
        return bytes(buf)

    def read_range(self, obj_id, start, length):
        """Read a byte slice of a stream without materializing multi-GB files."""
        end = start + length
        buf = bytearray(length)
        for log_addr, elen, phys_blk in self._get_extents(obj_id):
            eend = log_addr + elen
            if eend <= start:
                continue
            if log_addr >= end:
                break
            if phys_blk == 0:
                continue
            ov_s = max(start, log_addr)
            ov_e = min(end, eend)
            self.fd.seek(phys_blk * self.bs + (ov_s - log_addr))
            data = self.fd.read(ov_e - ov_s)
            buf[ov_s - start : ov_s - start + len(data)] = data
        return bytes(buf)

    def read_file(self, ino):
        info = self.read_inode(ino)
        if info is None:
            return None
        if info["bsd_flags"] & UF_COMPRESSED:
            xattrs = self.read_xattrs(ino)
            if "com.apple.decmpfs" in xattrs:
                kind, val = xattrs["com.apple.decmpfs"]
                if kind == "embedded":
                    return self._decompress_decmpfs(val, xattrs)
        return self.read_extents(info["private_id"], info["size"])

    def _decompress_decmpfs(self, hdr, xattrs):
        magic, ctype, usize = struct.unpack_from("<IIQ", hdr, 0)
        assert magic == 0x636D7066, f"Bad decmpfs magic {hex(magic)}"
        data = hdr[16:]
        if ctype == 3:  # zlib inline
            return _decode_chunk(data, "zlib", usize)
        if ctype == 7:  # lzvn inline
            return _decode_chunk(data, "lzvn", usize)
        if ctype == 9:  # literal / ZBM inline
            if data and data[0] in (0xCC, 0xFF) and len(data) - 1 == usize:
                return data[1:]
            return data[:usize]
        if ctype == 11:  # lzfse inline
            return _decode_chunk(data, "lzfse", usize)
        if ctype == 4:  # zlib in ResourceFork
            rkind, rval = xattrs["com.apple.ResourceFork"]
            assert rkind == "stream"
            rf_oid, rf_size = rval
            return self._decompress_rsrc(rf_oid, rf_size, usize, "zlib")
        if ctype == 8:  # lzvn in ResourceFork
            rkind, rval = xattrs["com.apple.ResourceFork"]
            assert rkind == "stream"
            rf_oid, rf_size = rval
            return self._decompress_rsrc(rf_oid, rf_size, usize, "lzvn")
        if ctype == 12:  # lzfse in ResourceFork
            rkind, rval = xattrs["com.apple.ResourceFork"]
            assert rkind == "stream"
            rf_oid, rf_size = rval
            return self._decompress_rsrc(rf_oid, rf_size, usize, "lzfse")
        raise ValueError(f"Unsupported decmpfs type {ctype}")

    def _decompress_rsrc(self, rf_oid, rf_size, usize, algo):
        # Apple resource fork header (big-endian): data_off(4), map_off(4), data_len(4), map_len(4)
        rf_hdr = self.read_range(rf_oid, 0, 16)
        data_off, map_off, data_len, map_len = struct.unpack(">IIII", rf_hdr)
        # First 4 bytes of data section: total length of compressed data (big-endian)
        # Inside: little-endian table of chunks: count(4), then (offset, size)*count
        base = data_off + 4
        if algo == "zlib":
            nchunks = struct.unpack("<I", self.read_range(rf_oid, base, 4))[0]
            tbl = self.read_range(rf_oid, base + 4, nchunks * 8)
            out = bytearray()
            for i in range(nchunks):
                off, sz = struct.unpack_from("<II", tbl, i * 8)
                chunk = self.read_range(rf_oid, base + off, sz)
                out.extend(_decode_chunk(chunk, "zlib", 65536))
            return bytes(out[:usize])
        else:
            # lzvn/lzfse: table of (count+1) LE uint32 offsets from base
            nchunks = (usize + 65535) // 65536
            tbl = self.read_range(rf_oid, base, (nchunks + 1) * 4)
            offs = struct.unpack(f"<{nchunks + 1}I", tbl)
            out = bytearray()
            for i in range(nchunks):
                off, nxt = offs[i], offs[i + 1]
                chunk = self.read_range(rf_oid, base + off, nxt - off)
                exp = min(65536, usize - len(out))
                if algo == "lzfse" and chunk and chunk[0] == 0xFF and len(chunk) == exp + 1:
                    out.extend(chunk[1:])
                elif algo == "lzvn" and chunk and chunk[0] == 0x06 and len(chunk) == exp + 1:
                    out.extend(chunk[1:])
                else:
                    out.extend(_decode_chunk(chunk, algo, exp))
            return bytes(out[:usize])

    def read_file_range(self, ino, start, length):
        """Read a byte range from either uncompressed or decmpfs rsrc file."""
        info = self.read_inode(ino)
        if info is None:
            return None
        if not (info["bsd_flags"] & UF_COMPRESSED):
            return self.read_range(info["private_id"], start, min(length, max(0, info["size"] - start)))
        xattrs = self.read_xattrs(ino)
        kind, hdr = xattrs["com.apple.decmpfs"]
        if kind != "embedded":
            raise ValueError("Non-embedded decmpfs")
        magic, ctype, usize = struct.unpack_from("<IIQ", hdr, 0)
        assert magic == 0x636D7066
        end = min(start + length, usize)
        if ctype in (3, 7, 9, 11):
            return self._decompress_decmpfs(hdr, xattrs)[start:end]
        algo = {4: "zlib", 8: "lzvn", 12: "lzfse"}[ctype]
        rkind, (rf_oid, rf_size) = xattrs["com.apple.ResourceFork"]
        assert rkind == "stream"
        rf_hdr = self.read_range(rf_oid, 0, 16)
        data_off = struct.unpack(">I", rf_hdr[:4])[0]
        base = data_off + 4
        c0 = start // 65536
        c1 = (end - 1) // 65536
        out = bytearray()
        if algo == "zlib":
            nchunks = struct.unpack("<I", self.read_range(rf_oid, base, 4))[0]
            tbl = self.read_range(rf_oid, base + 4 + c0 * 8, (c1 - c0 + 1) * 8)
            for idx in range(c0, c1 + 1):
                off, sz = struct.unpack_from("<II", tbl, (idx - c0) * 8)
                chunk = self.read_range(rf_oid, base + off, sz)
                dec = _decode_chunk(chunk, "zlib", 65536)
                out.extend(dec)
        else:
            tbl = self.read_range(rf_oid, base + c0 * 4, (c1 - c0 + 2) * 4)
            offs = struct.unpack(f"<{c1 - c0 + 2}I", tbl)
            for i in range(c1 - c0 + 1):
                idx = c0 + i
                off, nxt = offs[i], offs[i + 1]
                chunk = self.read_range(rf_oid, base + off, nxt - off)
                exp = min(65536, usize - idx * 65536)
                if algo == "lzfse" and chunk and chunk[0] == 0xFF and len(chunk) == exp + 1:
                    dec = chunk[1:]
                elif algo == "lzvn" and chunk and chunk[0] == 0x06 and len(chunk) == exp + 1:
                    dec = chunk[1:]
                else:
                    dec = _decode_chunk(chunk, algo, exp)
                out.extend(dec)
        rel = start - c0 * 65536
        return bytes(out[rel : rel + (end - start)])


if __name__ == "__main__":
    import sys
    vol = APFSVolume(sys.argv[1])
    print(f"Mounted RO (parsed): {vol.name} xid={vol.xid}")
    for p in sys.argv[2:]:
        res = vol.lookup(p)
        print(f"  {p} -> {res}")
        if res and res[1] == 4:
            ents = vol.list_dir(res[0])
            print(f"    ({len(ents)} entries): {[e[0] for e in ents[:15]]}")
    vol.close()
