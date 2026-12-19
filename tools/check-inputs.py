#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Read-only verifier for local/proprietary build inputs and host tools.

Never modifies files, never touches connected devices, never prints secrets.
Exit code is non-zero if any required input or required host tool is missing
or fails SHA-256 verification.
"""
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]

# Proprietary/local files pinned by build scripts and loader.json.
REQUIRED_FILES = [
    ("packages/d74ap/ipsw/22G100/kernelcache.decompressed",
     "6a90ce97f3b8927c69235a0cf01b0d01a16f36b30dcc15fcf5a0f2d695df1c9d",
     "D74AP iOS 18.6.2 (22G100) decompressed kernelcache"),
    ("packages/d74ap/ipsw/22G100/043-19426-102.dmg.aea.trustcache",
     "ed56ee1a360202f4577fd2b52b0aad756497a6b4eb5e304125a9749cc4bfc2a3",
     "22G100 OS trustcache IM4P file"),
    ("packages/d74ap/ipsw/22G100/043-19185-102.dmg.aea.trustcache",
     "c0e6ac4cd70eaa5c22f5c370bdba234cf1d509e9d679780dce3c4b86eb1e9665",
     "22G100 Cryptex trustcache IM4P file"),
    ("device/gpu/gen80900_aqe.fw",
     "b6bd6d188b67dec260f86844ecc22945e7258ae7f1e941e557a5128354629fe2",
     "PLR110 Adreno 829 AQE firmware"),
    ("device/gpu/gen80900_gmu.bin",
     "259c6a9f3b59333da4d99a966dc313853b571989b35022464ceb38e9aaef4e8c",
     "PLR110 Adreno 829 GMU firmware"),
    ("device/gpu/gen80900_sqe.fw",
     "3fd1691917e673b7fecfe8d9ac23799f7e96b647b9a28543a1dfae0718b578c1",
     "PLR110 Adreno 829 SQE firmware"),
    ("device/gpu/gen80900_zap.mbn",
     "e21300df92de0e6f5ab2c7714ada7efd863ee295622d7a543f515cbe283fdfe6",
     "PLR110 Adreno 829 ZAP firmware"),
    ("work/island/hid-device-22G100-d74ap.json",
     "6b0279f8d55e24d3f0f9d8433edbbfd2c9992f505086411d3fb0380942f564fe",
     "22G100 IOHIDDevice ABI fixture"),
    ("work/island/legacy-display-22G100-d74ap.json",
     "090f9fe8b03323c650d856f457f9cb6888a38a6f493ec47be5c4ea4f5ea8b753",
     "22G100 IOMobileFramebufferLegacy ABI fixture"),
    ("work/island/fileset-22G100-d74ap-symbols.json",
     "12d3133b3f9cd32a10eaae3840018919b9de05cf553647a8d4a20baf8e549e37",
     "22G100 fileset symbol map"),
    ("packages/d74ap/ipsw/22G100/OS.raw.dmg", None, "raw APFS for R57 userspace (see check-d74-volumes.py)"),
    ("packages/d74ap/ipsw/22G100/SystemOS.raw.dmg", None, "D74AP system cryptex"),
    ("work/island/host/plans.c", None, "local verified root tables"),
    ("work/island/driver/PlrVolatileInput.hpp", None, "local seed binding"),
    ("work/island/volumes.json", None, "D74AP raw volume references"),
    ("work/island/data.json", None, "D74AP Data reference"),
    ("work/root-src/zstddeclib.c",
     "652988cba1558b40363a2919fa87ec3c7871de0d0c8eb19978f273a1b1ede91b", "Zstd 1.5.7 decoder"),
    ("work/dtc-1.8.1/dtc", None, "offline device tree compiler"),
    ("work/fw-d74/out/DarwinBoot-PLR.c", None, "input for the firmware overlay"),
    ("work/fw-d74/out/media.json", None, "host-side RAM media plan"),
    ("packages/d74ap/data/seed.json", None, "22G100 Data seed metadata"),
    ("packages/d74ap/data/template.json", None, "22G100 Data template manifest"),
    ("packages/d74ap/data/data.dbr", None, "22G100 packed RAM Data seed"),
    ("device/live.dts", None, "PLR110 extracted device tree source"),
    ("work/collect.log", None, "PLR110 GPU firmware collection SHA-256 log"),
    ("work/full74/evidence/pmgr-122817/d74ap.json", None, "PMGR 22G100 spec"),
    ("work/full74/evidence/watchdog-081645/provider.json", None, "Watchdog provider spec"),
    ("work/full74/evidence/community-log/qcom-usb.tgz", None, "QcomXnuUsbDebug archive"),
]

REQUIRED_DIRS = [
    ("port-full74/UniXNU/scripts", "staged CLI with board overlay"),
    ("work/board/ramroot/host/vendor", "RAM volume headers and libraries"),
    ("device/wifi", "WCN7750 firmware for the add-on"),
    ("work/plr110-fw-cache/adsp", "DSP firmware"),
    ("work/plr110-fw-cache/tfa", "PLR110 playback profile and calibration"),
    ("work/plr110-fw-cache/bt", "ORNE firmware"),
    ("work/mu-high74/uefi/mu", "Mu staging inputs"),
    ("work/mu-order/uefi/mu", "Mu staging inputs"),
    ("work/fw-link74", "firmware linker templates"),
    ("work/plr-cable", "firmware transport templates"),
    ("work/hid-path/src", "HID routing headers (TouchRoute.hpp)"),
    ("work/payload/mtools-4.0.50", "Local mtools binaries for FAT32 image build"),
    ("work/full74/uefi/mu", "Mu UEFI workspace for macanPkg"),
    ("work/mu-tools/edk2/BaseTools", "EDK2 BaseTools"),
    ("work/venv", "Project Python virtualenv"),
]

HOME = Path.home()
ANDROID_SDK = Path(os.environ.get("PLR_ANDROID_SDK", str(HOME / "Library/Android/sdk")))
REQUIRED_SDK_DIRS = [
    (ANDROID_SDK / "ndk/28.2.13676358", "Android NDK 28.2.13676358 (CLANGPDB)"),
    (ANDROID_SDK / "ndk/30.0.16248370", "Android NDK 30.0.16248370 (llvm-objcopy)"),
]


def sha256_file(p: Path) -> str:
    h = hashlib.sha256()
    with p.open("rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def run_ver(cmd: list[str]) -> str | None:
    try:
        r = subprocess.run(cmd, capture_output=True, text=True, timeout=5)
        return (r.stdout or r.stderr).strip().splitlines()[0] if r.returncode == 0 else None
    except Exception:
        return None


def main() -> int:
    missing = 0
    mismatch = 0

    print("=== Proprietary / Local Inputs (R57 selected inputs) ===")
    for rel, expected, desc in REQUIRED_FILES:
        p = ROOT / rel
        if not p.is_file():
            print(f"MISSING   {rel}  ({desc})")
            missing += 1
        elif expected:
            actual = sha256_file(p)
            if actual == expected:
                print(f"OK        {rel}")
            else:
                print(f"MISMATCH  {rel}: got {actual[:12]} expected {expected[:12]}")
                mismatch += 1
        else:
            print(f"OK        {rel}")

    print("\n=== Local Tool / Workspace Directories ===")
    for rel, desc in REQUIRED_DIRS:
        p = ROOT / rel
        if p.exists():
            print(f"OK        {rel}")
        else:
            print(f"MISSING   {rel}  ({desc})")
            missing += 1
    for p, desc in REQUIRED_SDK_DIRS:
        if p.is_dir():
            print(f"OK        {p}  ({desc})")
        else:
            print(f"MISSING   {p}  ({desc})")
            missing += 1

    print("\n=== Host Tools (Required) ===")
    py_ok = sys.version_info >= (3, 11)
    print(f"{'OK       ' if py_ok else 'MISSING  '} python3 >= 3.11 (got {sys.version.split()[0]})")
    if not py_ok:
        missing += 1
    for tool in ("xcrun", "git"):
        path = shutil.which(tool)
        print(f"{'OK       ' if path else 'MISSING  '} {tool} ({path or 'not found'})")
        if not path:
            missing += 1
    adb = shutil.which("adb") or (
        str(ANDROID_SDK / "platform-tools/adb")
        if (ANDROID_SDK / "platform-tools/adb").is_file() else None
    )
    print(f"{'OK       ' if adb else 'OPTIONAL '} adb ({adb or 'not found; only needed for device ops'})")

    print("\n=== Turnip Stage-2 Tools & SDK (PATH hints only, not included in missing count) ===")
    for tool in ("meson", "ninja", "glslangValidator", "ld64.lld"):
        p = shutil.which(tool)
        print(f"{'OK       ' if p else 'MISSING  '} {tool} ({p or 'install for Turnip Stage 2'})")
    bison = run_ver(["bison", "--version"])
    bison_ok = False
    if bison:
        m = re.search(r"(\d+)\.(\d+)", bison)
        bison_ok = bool(m and (int(m.group(1)), int(m.group(2))) >= (3, 7))
    print(f"{'OK       ' if bison_ok else 'MISSING  '} bison >= 3.7 ({bison or 'not found'})")
    cargo_bin = HOME / ".cargo/bin/rustc"
    rustc = shutil.which("rustc") or (str(cargo_bin) if cargo_bin.is_file() else None)
    rver = run_ver([rustc, "--version"]) if rustc else None
    print(f"{'OK       ' if (rver and '1.98' in rver) else 'MISSING  '} rustc 1.98.0 + rust-src ({rver or 'not found'})")
    iphone_sdk = Path("/Applications/Xcode.app/Contents/Developer/Platforms/iPhoneOS.platform/Developer/SDKs")
    print(f"{'OK       ' if iphone_sdk.is_dir() else 'MISSING  '} iPhoneOS.sdk ({iphone_sdk})")

    # Cross-check gen80900 hashes if all exist, otherwise check already handled above.
    print(f"\nSummary: missing={missing} mismatch={mismatch}")
    return 1 if (missing or mismatch) else 0


if __name__ == "__main__":
    raise SystemExit(main())
