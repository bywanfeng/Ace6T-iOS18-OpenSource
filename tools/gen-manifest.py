#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Generate or verify deps/manifest.json from local upstream git checkouts.

Usage:
  python3 -B tools/gen-manifest.py --write   # regenerate deps/manifest.json
  python3 -B tools/gen-manifest.py --check   # verify local checkouts match manifest
"""
import argparse
import json
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
MANIFEST = ROOT / "deps" / "manifest.json"

# Fallback URLs verified from local FETCH_HEAD/log/build scripts for checkouts
# whose .git has neither an origin remote nor a FETCH_HEAD URL.
KNOWN_URLS = {
    "work/board/pinned/AdrenoMetal": "https://github.com/UniXNU/AdrenoMetal.git",
    "work/board/pinned/ArmCpu": "https://github.com/UniXNU/ArmCpu.git",
    "work/board/pinned/DarwinBoot": "https://github.com/UniXNU/DarwinBoot.git",
    "work/board/pinned/RamBlock": "https://github.com/UniXNU/RamBlock.git",
    "work/board/pinned/ShengHidInput": "https://github.com/UniXNU/ShengHidInput.git",
    "work/board/pinned/ShengUfs": "https://github.com/UniXNU/ShengUfs.git",
    "work/board/pinned/XnuPrelink": "https://github.com/UniXNU/XnuPrelink.git",
    "work/board/pinned/Adreno740": "https://github.com/UniXNU/Adreno740.git",
    "work/board/pinned/ArmSmmu4K": "https://github.com/UniXNU/ArmSmmu4K.git",
    "work/board/pinned/GopFramebuffer": "https://github.com/UniXNU/GopFramebuffer.git",
    "work/board/pinned/UniXNU-ace6t": "https://github.com/zhangxucheng018/UniXNU-ace6t.git",
    "work/board/pinned/UniXNU-ace6t-ios27": "https://github.com/zhangxucheng018/UniXNU-ace6t-ios27.git",
    "work/board/pinned/VirtioMmioBlock": "https://github.com/UniXNU/VirtioMmioBlock.git",
    "work/board/ramroot/VerifiedRoot": "https://github.com/UniXNU/VerifiedRoot.git",
    "work/root-src/IOStorageFamily": "https://github.com/apple-oss-distributions/IOStorageFamily.git",
}

# Pinned inputs for the kernel, userspace and firmware build
# and build scripts (plus work/ios18/ci and work/ios18/nuwa-locked).
EXPLICIT_REQUIRED = {
    "work/ios18/GopFramebuffer-96c1834": "NativeGOPWire.h and NativeHalfCodes.h for the R57 Metal plugin",
    "work/ios18/nuwa": "22G100 Wi-Fi, QRTR, camera HAL and fuxi-logdump source (separate from nuwa-locked)",
    "work/board/pinned/RamBlock": "SparseDisk.h source for the RAM volume vendor staging directory",
    "work/board/pinned/ShengUfs": "RootPublication.h source for the RAM volume vendor staging directory",
    "work/ios18/ci": "UniXNU main framework pinned by port-full74/build.py & payload.py",
    "work/ios18/nuwa-locked": "prelink overlay, ShengPlatformPower, SoftwareAesProbe, legacy display generator",
    "work/ios18/AdrenoMetal-bfb49d4": "OriginalAcceleratorABI.h & NativeOfflineAccelerator.cpp (22G100)",
    "work/ios18/XnuPrelink-34c8064": "kit:XnuPrelink pinned by port-full74/inputs.json",
    "work/ios18/AppleKeyStoreState-309cf58": "driver:AppleKeyStoreState pinned by port-full74/inputs.json",
    "work/ios18/SoftwareAES-e060206": "driver:SoftwareAES pinned by port-full74/inputs.json",
    "work/ios18/xnu": "refer:xnu (xnu-11417.140.69) pinned by port-full74/inputs.json",
    "work/board/pinned/UniXNU-ace6t": "A829 GMU/SMMU backend & ArmCpu IPI patch source",
    "work/board/pinned/UniXNU-ace6t-ios27": "S3910 touch driver & reference for 12-slot A829 UserClient",
    "work/board/pinned/ArmSmmu4K": "SMMU 4 KiB page-table builder",
    "work/board/pinned/ShengHidInput": "HID digitizer report descriptor",
    "work/board/pinned/DarwinBoot": "EFI loader commit pinned by loader.json",
    "work/board/ramroot/VerifiedRoot": "kit:VerifiedRoot pinned by port-full74/inputs.json",
    "work/root-src/IOStorageFamily": "refer:IOStorageFamily pinned by port-full74/inputs.json",
    "work/xnu-build/source/ArmCpu": "driver:ArmCpu pinned by port-full74/inputs.json",
    "work/xnu-build/source/ArmDTPlatform": "driver:ArmDTPlatform pinned by port-full74/inputs.json",
    "work/xnu-build/source/QcomGeniSpi": "driver:QcomGeniSpi pinned by port-full74/inputs.json",
    "work/xnu-build/source/GopFramebuffer": "driver:GopFramebuffer pinned by port-full74/inputs.json",
    "work/xnu-build/source/IOHIDFamily": "refer:IOHIDFamily pinned by port-full74/inputs.json",
    "work/xnu-build/source/libplatform": "refer:libplatform pinned by port-full74/inputs.json",
    "work/xnu-build/source/libdispatch": "refer:libdispatch pinned by port-full74/inputs.json",
    "work/xnu-build/source/AvailabilityVersions": "refer:AvailabilityVersions pinned by port-full74/inputs.json",
    "work/xnu-build/source/libpthread": "refer:libpthread pinned by port-full74/inputs.json",
    "work/xnu-build/source/corecrypto-2023": "refer:corecrypto-2023 pinned by port-full74/inputs.json",
}

# R57 always packages the Metal bundle. AdrenoMetal itself is already in EXPLICIT_REQUIRED.
TURNIP_STAGE2 = [
    {
        "path": "work/turnip/mesa",
        "url": "https://gitlab.freedesktop.org/mesa/mesa.git",
        "commit": "85fda3b36405bcaea8bffc64aa4f2651dc90770d",
        "required": True,
        "stage": "turnip-stage2",
        "notes": "Requires the 36 ordered patches in the pinned UniXNU adreno-compiler-inputs.json."
    },
    {
        "path": "work/turnip/metal2vulkan",
        "url": "https://github.com/UniXNU/metal2vulkan.git",
        "commit": "87a869f7fc4b73265d4812c40d8cccb6a83c7b17",
        "required": True,
        "stage": "turnip-stage2",
        "notes": "Clean base for the staged Metal bridge."
    },
    {
        "path": "work/turnip/Adreno740",
        "url": "https://github.com/UniXNU/Adreno740.git",
        "commit": "18384cb4f5ed73538c05c16ee5e66b8015f39028",
        "required": True,
        "stage": "turnip-stage2",
        "notes": "Turnip user ABI. Distinct from work/board/pinned/Adreno740."
    },
    {
        "path": "work/turnip/AdrenoPM4",
        "url": "https://github.com/UniXNU/AdrenoPM4.git",
        "commit": "282606b528b2595bc4274ea7490b62b323f35a5f",
        "required": True,
        "stage": "turnip-stage2",
        "notes": "PM4 helpers compiled into the R57 Metal bundle."
    }
]


def git_out(repo: Path, *args: str) -> str:
    try:
        r = subprocess.run(
            ["git", "-C", str(repo), *args],
            capture_output=True, text=True, timeout=10,
        )
        return r.stdout.strip() if r.returncode == 0 else ""
    except Exception:
        return ""


def find_checkouts() -> list[Path]:
    found = set()
    for base in ("work", "port-full74"):
        bp = ROOT / base
        if not bp.is_dir():
            continue
        for p in bp.rglob(".git"):
            rel = p.parent.relative_to(ROOT).as_posix()
            if rel.startswith(("port-full74/out/", "work/full74/out/", "work/turnip/",
                               "work/community-research/", "work/r57-scratch/")):
                continue
            if rel.count("/") <= 4:
                found.add(p.parent)
    return sorted(found, key=lambda x: x.relative_to(ROOT).as_posix())


def resolve_url(repo: Path, rel: str) -> str | None:
    url = git_out(repo, "remote", "get-url", "origin")
    if url:
        return url
    fh = repo / ".git" / "FETCH_HEAD"
    if fh.is_file():
        text = fh.read_text(errors="ignore")
        m = re.search(r"https?://\S+", text)
        if m:
            u = m.group(0).rstrip(".,)")
            if not u.endswith(".git"):
                u += ".git"
            return u
    return KNOWN_URLS.get(rel)


def collect_script_text() -> str:
    chunks = []
    for pat in ("port-full74/*.py", "port-full74/device/scripts/*.py",
                "work/full74/*.py", "work/full74/*.sh", "scripts/*.py", "scripts/*.sh"):
        for f in ROOT.glob(pat):
            try:
                chunks.append(f.read_text(errors="ignore"))
            except Exception:
                pass
    return "\n".join(chunks)


def build_manifest() -> dict:
    script_text = collect_script_text()
    repos = []
    for repo in find_checkouts():
        rel = repo.relative_to(ROOT).as_posix()
        head = git_out(repo, "rev-parse", "HEAD")
        if not head or not re.fullmatch(r"[0-9a-f]{40}", head):
            continue
        url = resolve_url(repo, rel)
        req = rel in EXPLICIT_REQUIRED
        notes = EXPLICIT_REQUIRED.get(rel, "")
        if not req and rel in script_text and not rel.startswith("work/ram/"):
            req = True
            notes = "Referenced directly by tracked build script."
        if url is None:
            notes = (notes + " " if notes else "") + "No local remote URL; obtain from maintainer."
        repos.append({
            "path": rel,
            "url": url,
            "commit": head,
            "required": req,
            "stage": "build" if req else "reference",
            "notes": notes,
        })
    return {
        "schema": 1,
        "description": "Pinned upstream git checkouts for Ace6T-iOS18 (PLR110 / D74AP 22G100). Never vendor large trees into git.",
        "repositories": repos,
        "turnip_stage2": TURNIP_STAGE2,
    }


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    group = ap.add_mutually_exclusive_group(required=True)
    group.add_argument("--write", action="store_true")
    group.add_argument("--check", action="store_true")
    args = ap.parse_args()

    if args.write:
        manifest = build_manifest()
        MANIFEST.parent.mkdir(parents=True, exist_ok=True)
        MANIFEST.write_text(json.dumps(manifest, indent=2, ensure_ascii=False) + "\n")
        req_count = sum(1 for r in manifest["repositories"] if r["required"])
        print(f"Wrote {MANIFEST.relative_to(ROOT)}: {len(manifest['repositories'])} repos ({req_count} required) + {len(manifest['turnip_stage2'])} turnip-stage2 pins")
        return 0

    if not MANIFEST.is_file():
        print(f"ERROR: {MANIFEST} missing", file=sys.stderr)
        return 1
    saved = json.loads(MANIFEST.read_text())
    mismatches = 0
    if saved.get("turnip_stage2") != TURNIP_STAGE2:
        print("FAIL: Turnip pins differ from the checked-in generator")
        return 1
    entries = saved["repositories"] + TURNIP_STAGE2
    required = {r["path"] for r in entries if r["required"]}
    if not EXPLICIT_REQUIRED.keys() <= required or len({r["path"] for r in entries}) != len(entries):
        print("FAIL: missing required inputs or duplicate paths")
        return 1
    checked = 0
    for entry in entries:
        p = ROOT / entry["path"]
        if not (p / ".git").exists():
            if entry.get("required"):
                print(f"MISSING  {entry['path']} (expected {entry['commit'][:12]})")
                mismatches += 1
            continue
        checked += 1
        head = git_out(p, "rev-parse", "HEAD")
        if head != entry["commit"]:
            print(f"MISMATCH {entry['path']}: local={head[:12]} manifest={entry['commit'][:12]}")
            mismatches += 1
    if mismatches:
        print(f"FAIL: {mismatches} mismatch(es) or missing required checkout(s)")
        return 1
    print(f"OK: {checked}/{len(entries)} pinned commits match ({len(required)} required)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
