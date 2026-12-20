#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Optional, offline D74AP 22G100 source and ABI checks for the Settings probe.

Only use trusted local OS.raw.dmg and SystemOS.raw.dmg. No mounting or running
iOS code. With --catalog, assetutil reads temporary copies of two stock catalogs.
"""
import argparse
from collections import Counter
from contextlib import closing
import hashlib
import json
from pathlib import Path
import plistlib
import re
import runpy
import struct
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[3]
bridge = runpy.run_path(str(ROOT / "tools/check-plr-bridge.py"))
IMAGES, APFSVolume = bridge["IMAGES"], bridge["APFSVolume"]
TYPE = "com.apple.graphic-icon."
TABLE = "com.apple.IconServices.ImageDescriptor.TableUIName"
GLYPHS = "/System/Library/PrivateFrameworks/SFSymbols.framework/CoreGlyphs.bundle/"
EXPECTED = {"wifi": ("wifi", "blue"), "battery": ("battery.100", "green"), "gear": ("gear", "gray")}


def signed(value, bits):
    return value - (1 << bits) if value & (1 << (bits - 1)) else value


def page(pc, insn):
    assert insn & 0x9f000000 == 0x90000000
    return (pc & ~4095) + (signed(((insn >> 5) & 0x7ffff) * 4 + ((insn >> 29) & 3), 21) << 12)


def branch(pc, insn):
    assert insn & 0xfc000000 == 0x94000000
    return pc + 4 * signed(insn & 0x3ffffff, 26)


def app_checks(app):
    """Resolve arm64e selector, import, shared descriptor and call sites in stock Preferences."""
    digest = hashlib.sha256(app).hexdigest()
    assert digest == "be8865d79e52e85328e7ab473117f555e6e9903b018e37ab01c1d07c670ff181"
    load = dict(bridge["commands"](app))
    off, = struct.unpack_from("<I", load[0x80000034], 8)
    io, so, count, fmt = struct.unpack_from("<4I", app, off + 8)
    assert fmt == 1 and 0 < count <= 65536
    base = 0x100000000

    def word(pc):
        return struct.unpack_from("<I", app, pc - base)[0]

    def slot(pc, store=False):
        a, b = word(pc - 4), word(pc)
        assert b & 0xffc00000 == (0xf9000000 if store else 0xf9400000)
        assert a & 31 == (b >> 5) & 31
        return page(pc - 4, a) + ((b >> 10) & 4095) * 8

    def name(addr):
        raw, = struct.unpack_from("<Q", app, addr - base)
        if not (raw & 1 << 62):
            return bridge["cstring"](app, raw & 0xffffffff)
        index = raw & 0xffffff
        assert index < count
        symbol, = struct.unpack_from("<I", app, off + io + 4 * index)
        return bridge["cstring"](app, off + so + (symbol >> 9))

    def call(pc):
        stub = branch(pc, word(pc))
        add = word(stub + 4)
        assert add & 0xffc003ff == 0x91000231 and word(stub + 8) == 0xf9400230
        return name(page(stub, word(stub)) + ((add >> 10) & 4095))

    assert name(slot(0x100007158)) == "_kISImageDescriptorTableUIName"
    assert name(slot(0x100007164)) == "_OBJC_CLASS_$_ISImageDescriptor"
    assert name(slot(0x10000717c)) == "imageDescriptorNamed:" and call(0x100007188) == "_objc_msgSend"
    shared = slot(0x1000071a0, store=True)
    paths = {}
    for delta, init in [(0, "initWithType:"), (0x114, "initWithBundleIdentifier:")]:
        assert name(slot(0x10002ece8 + delta)) == "_OBJC_CLASS_$_ISIcon"
        assert name(slot(0x10002ed20 + delta)) == init and call(0x10002ed2c + delta) == "_objc_msgSend"
        assert slot(0x10002ed4c + delta) == shared
        assert name(slot(0x10002ed8c + delta)) == "setScale:" and call(0x10002ed98 + delta) == "_objc_msgSend"
        assert name(slot(0x10002eda0 + delta)) == "setDrawBorder:" and word(0x10002eda8 + delta) == 0x52800022
        assert call(0x10002edac + delta) == "_objc_msgSend"
        assert "_IconServices_SwiftUI05AsyncA5ImageV4icon10descriptor" in call(0x10002edbc + delta)
        paths[init] = hex(0x10002ed20 + delta)
    # A second call path passes a nil descriptor. Do not generalize the 29 pt route to every icon.
    assert name(slot(0x100076c84)) == "initWithType:" and word(0x100076ca4) == 0xd2800001
    assert call(0x100076ca8) == call(0x10002edbc)
    return dict(sha256=digest, table_ui_calls=paths, other_nil_descriptor_call=hex(0x100076ca8))


def cache_checks(cache):
    """Read compact Objective-C method lists and a few pinned 22G100 instructions."""
    base = cache.parts[0][0]

    def u64(addr):
        return struct.unpack("<Q", cache.memory(addr, 8))[0]

    def word(addr):
        return struct.unpack("<I", cache.memory(addr, 4))[0]

    def ptr(addr):
        return base + (u64(addr) & 0x3ffffffff)

    def text(addr):
        return bridge["cstring"](cache.memory(addr, 240), 0)

    selector_base = base + u64(base + u64(base + 0x1d0) + 48)
    methods = {}
    for lib in ("IconServices", "IconFoundation"):
        path, = [p for p in cache.images if p.endswith("/" + lib)]
        sections, exports = cache.library(path)
        if lib == "IconServices":
            constant = ptr(exports["_kISImageDescriptorTableUIName"])
            assert text(ptr(constant + 16)) == TABLE and u64(constant + 24) == len(TABLE)
            assert page(0x1aeba8c78, word(0x1aeba8c78)) + ((word(0x1aeba8c7c) >> 10) & 4095) == constant
            # The TableUI case initializes both dimensions with fmov d9/d10, #29.0.
            assert (word(0x1aeba8c88), word(0x1aeba8c94)) == (0x1e67b009, 0x1e67b00a)
            stubs, length = sections[b"__objc_stubs"]
            for pc, wanted in {
                0x1aeba8c84: "isEqualToString:", 0x1aeba8d80: "initWithSize:scale:",
                0x1aeba86bc: "findOrRegisterIcon:",
                0x1aeba8454: "symbolForTypeIdentifier:withResolutionStrategy:variantOptions:error:",
                0x1aebb6c24: "_placeholderImageWithImageDescriptor:markAsPlaceholder:fallbackTypeID:referenceIcon:",
            }.items():
                dest = branch(pc, word(pc))
                assert stubs <= dest < stubs + length and word(dest + 4) & 0xffc003ff == 0xf9400021
                ref = page(dest, word(dest)) + ((word(dest + 4) >> 10) & 4095) * 8
                assert text(ptr(ref)) == wanted
        classes, size = sections[b"__objc_classlist"]
        start, length = sections[b"__objc_methlist"]
        for field in range(classes, classes + size, 8):
            cls = ptr(field)
            data = ptr(cls + 32) & ~7
            name = text(ptr(data + 24))
            if name not in {"ISIconFactory", "ISIcon", "ISImageDescriptor", "IFImage",
                            "IFConcreteImage", "IFPlaceholderImage", "IFSymbolImage", "ISTypeIcon"}:
                continue
            for sign, info in [("-", data), ("+", ptr(ptr(cls) + 32) & ~7)]:
                entry = ptr(info + 32)
                lists = [entry]
                if entry & 1:
                    entry &= ~1
                    assert word(entry) == 8 and word(entry + 4) <= 512
                    positions = range(entry + 8, entry + 8 + 8 * word(entry + 4), 8)
                    lists = [p + signed(u64(p) >> 16, 48) for p in positions]
                for m in lists:
                    if not start <= m < start + length:
                        continue
                    n = word(m + 4)
                    assert word(m) & 0xc0000000 == 0xc0000000 and m + 8 + 12 * n <= start + length
                    for pos in range(m + 8, m + 8 + 12 * n, 12):
                        offset, typ, imp = struct.unpack("<iii", cache.memory(pos, 12))
                        key = sign + name + "." + text(selector_base + offset)
                        methods[key] = (text(pos + 4 + typ), hex(pos + 8 + imp))

    needed = {
        "-ISIconFactory.initWithType:": "@24@0:8@16",
        "-ISIconFactory.initWithBundleIdentifier:": "@24@0:8@16",
        "-ISIcon.imageForImageDescriptor:": "@24@0:8@16",
        "-ISIcon.CGImageForImageDescriptor:": "^{CGImage=}24@0:8@16",
        "+ISImageDescriptor.imageDescriptorNamed:": "@24@0:8@16",
        "-ISImageDescriptor.size": "{CGSize=dd}16@0:8",
        "-ISImageDescriptor.setScale:": "v24@0:8d16",
        "-ISImageDescriptor.setDrawBorder:": "v20@0:8B16",
        "-ISTypeIcon.symbol": "@16@0:8",
        **{"-" + c + ".placeholder": "B16@0:8" for c in ("IFImage", "IFConcreteImage", "IFPlaceholderImage")},
        **{"-" + c + ".CGImage": "^{CGImage=}16@0:8" for c in ("IFSymbolImage", "IFConcreteImage", "IFPlaceholderImage")},
    }
    probe = (ROOT / "port-full74/device/package/PlrGraphicProbe.inc").read_text()
    assert TABLE in probe and all(TYPE + name in probe for name in EXPECTED)
    for name, typ in needed.items():
        assert methods[name][0] == typ, name
        if name not in ("-ISTypeIcon.symbol", "-ISIcon.CGImageForImageDescriptor:"):
            assert typ in probe and name.split(".", 1)[1] in probe
    return dict(cache_uuid=bridge["CACHE_UUID"], table_ui_name=TABLE, points=29,
                abi={name: methods[name] for name in sorted(needed)})


def catalog(data):
    """Count stock renditions. Decode incremental JSON instead of retaining the full glyph report."""
    rows = Counter()
    with tempfile.TemporaryDirectory() as tmp:
        car = Path(tmp) / "Assets.car"
        car.write_bytes(data)
        del data
        with subprocess.Popen(["/usr/bin/assetutil", "--info", str(car)],
                              stdout=subprocess.PIPE, encoding="utf-8") as proc:
            decoder = json.JSONDecoder()
            pending = ""
            try:
                while block := proc.stdout.read(128 * 1024):
                    pending += block
                    assert len(pending) < 4 * 1024 * 1024
                    pos = 0
                    while (start := pending.find("{", pos)) != -1:
                        assert pending[pos:start].strip() == ("," if rows else "[")
                        try:
                            row, pos = decoder.raw_decode(pending, start)
                        except json.JSONDecodeError:
                            break
                        rows[(row.get("Name"), row.get("AssetType"))] += 1
                    pending = pending[pos:]
                assert proc.wait() == 0 and pending.strip() == "]" and rows
            finally:
                if proc.poll() is None:
                    proc.kill()
    return rows


def os_checks(vol, catalogs):
    def read(path):
        return vol.read_file(bridge["inode"](vol, path))

    def plist(path):
        return plistlib.loads(read(path))

    core = "/System/Library/CoreServices/"
    version = plist(core + "SystemVersion.plist")
    assert (version["ProductVersion"], version["ProductBuildVersion"]) == ("18.6.2", "22G100")
    app = read("/Applications/Preferences.app/Preferences")
    report = app_checks(app)
    mobile = plist(core + "MobileCoreTypes.bundle/Info.plist")
    declared = {row["UTTypeIdentifier"]: row for row in mobile["UTImportedTypeDeclarations"]}
    types = set(s.decode() for s in re.findall(rb"com\.apple\.graphic-icon\.[a-z0-9.-]+", app))
    assert len(types) == 40 and types <= declared.keys()
    configs = {k: declared[k]["UTTypeIcons"].get("ISGraphicIconConfiguration") for k in types}
    assert {k for k, value in configs.items() if not value} == {TYPE + "payment-and-contactless"}
    aliases = plist(GLYPHS + "name_aliases.strings")
    order = set(plist(GLYPHS + "symbol_order.plist"))
    assert aliases["battery.100"] == "battery.100percent"
    symbols = {}
    for name, (symbol, color) in EXPECTED.items():
        config = configs[TYPE + name]
        assert (config["ISSymbolName"], config["ISEnclosureColor"], config["ISSymbolColor"]) == (symbol, color, "white")
        canonical = aliases.get(symbol, symbol)
        assert canonical in order
        symbols[name] = dict(symbol=symbol, canonical=canonical, enclosure=color)
    report.update(type_count=len(types), configured=sum(bool(x) for x in configs.values()),
                  symbols=symbols, catalog_checked=catalogs)
    if catalogs:
        bundle = catalog(read("/Applications/Preferences.app/Assets.car"))
        assert {name for name, kind in bundle if name} == {"AppIcon", "AskSiriHow"}
        assets = catalog(read(GLYPHS + "Assets.car"))
        for row in symbols.values():
            row["renditions"] = {kind: assets[row["canonical"], kind] for kind in ("Vector Glyph", "Image")}
            assert all(row["renditions"].values())
    return report


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("--catalog", action="store_true", help="also inspect both .car catalogs on macOS")
    args = cli.parse_args()
    with closing(APFSVolume(str(IMAGES / "OS.raw.dmg"))) as os_vol:
        report = os_checks(os_vol, args.catalog)
    with closing(APFSVolume(str(IMAGES / "SystemOS.raw.dmg"))) as sys_vol:
        report.update(cache_checks(bridge["Cache"](sys_vol)))
    print(json.dumps(dict(build="22G100", runtime="unverified", **report), indent=2, sort_keys=True))


if __name__ == "__main__":
    main()
