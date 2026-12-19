#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Bootstrap upstream git checkouts listed in deps/manifest.json.

Default mode is --dry-run (prints plan without modifying anything).
Pass --apply to clone missing checkouts and detach at their pinned commits.
Never touches packages/, backups/, device/, or any connected hardware.
"""
import argparse
import json
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
MANIFEST = ROOT / "deps" / "manifest.json"
FORBIDDEN_PREFIXES = ("packages/", "backups/", "device/")


def git_out(repo: Path, *args: str) -> str:
    r = subprocess.run(
        ["git", "-C", str(repo), *args],
        capture_output=True, text=True,
    )
    return r.stdout.strip() if r.returncode == 0 else ""


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--apply", action="store_true", help="Clone missing repositories")
    ap.add_argument("--dry-run", action="store_true", help="Print plan only (default)")
    ap.add_argument("--all", action="store_true", help="Include optional reference repos")
    ap.add_argument("--turnip-stage2", action="store_true", help="Also include Turnip Stage-2 repos")
    args = ap.parse_args()
    do_apply = args.apply and not args.dry_run

    data = json.loads(MANIFEST.read_text())
    entries = list(data.get("repositories", []))
    if args.turnip_stage2:
        entries.extend(data.get("turnip_stage2", []))

    seen = set()
    plan_ok = plan_clone = plan_warn = plan_manual = plan_manual_req = 0
    for entry in entries:
        rel = entry["path"]
        if rel in seen:
            continue
        seen.add(rel)
        if any(rel.startswith(p) for p in FORBIDDEN_PREFIXES):
            print(f"SKIP-FORBIDDEN {rel}")
            continue
        is_req = bool(entry.get("required"))
        if not args.all and not is_req and entry.get("stage") != "turnip-stage2":
            continue
        if entry.get("stage") == "turnip-stage2" and not args.turnip_stage2:
            continue

        dest = ROOT / rel
        commit = entry["commit"]
        url = entry.get("url")
        if dest.exists():
            if (dest / ".git").exists():
                head = git_out(dest, "rev-parse", "HEAD")
                dirty = git_out(dest, "status", "--porcelain", "--untracked-files=no")
                if head == commit and not dirty:
                    print(f"OK      {rel} @ {commit[:12]}")
                    plan_ok += 1
                else:
                    msg = []
                    if head != commit:
                        msg.append(f"HEAD={head[:12]} expected={commit[:12]}")
                    if dirty:
                        msg.append("dirty tracked files")
                    print(f"WARN    {rel}: {', '.join(msg)} (leaving untouched)")
                    plan_warn += 1
            else:
                print(f"WARN    {rel}: exists but is not a git repo (leaving untouched)")
                plan_warn += 1
            continue

        if not url:
            print(f"MANUAL  {rel} @ {commit[:12]} — {entry.get('notes', 'obtain from maintainer')}")
            plan_manual += 1
            if is_req:
                plan_manual_req += 1
            continue

        print(f"CLONE   {rel} <- {url} @ {commit[:12]}")
        plan_clone += 1
        if do_apply:
            dest.parent.mkdir(parents=True, exist_ok=True)
            subprocess.run(
                ["git", "clone", "--filter=blob:none", "--no-checkout", url, str(dest)],
                check=True,
            )
            subprocess.run(["git", "-C", str(dest), "checkout", "--detach", commit], check=True)

    mode = "APPLY" if do_apply else "DRY-RUN"
    print(f"\n[{mode}] ok={plan_ok} clone={plan_clone} warn={plan_warn} manual={plan_manual}")
    if plan_manual_req:
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
