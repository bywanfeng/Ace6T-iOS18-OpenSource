#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Follow PLR110 XNU and FXLOG lines written by work/full74/xnuusb.py.

Reads only the capture files. It never opens USB, starts a boot, or changes pending.
"""
import argparse
from collections import deque
import os
from pathlib import Path
import re
import sys
import time

OUT = Path(__file__).resolve().parents[1] / "work/full74/out"
BOOT = re.compile(r"[0-9a-fA-F]{16}")
FX = re.compile(r"\bFXLOG\s+(?:(?:\d+\.\d+)\s+([^\s\[]+)\[\d+\])?")
ALERT = re.compile(r"panic|fault|sigbus|sigabrt|crash|fail|timeout|error|dropped", re.I)


def capture(root, boot):
    if boot:
        return root / boot / "xnu.log"
    try:
        pending = (root / "pending").read_text().strip()
        if BOOT.fullmatch(pending):
            return root / pending / "xnu.log"
    except OSError:
        pass
    latest = None
    for path in root.glob("*/xnu.log"):
        if not BOOT.fullmatch(path.parent.name):
            continue
        try:
            candidate = (path.stat().st_mtime_ns, path)
        except FileNotFoundError:
            continue
        if latest is None or candidate > latest:
            latest = candidate
    return latest[1] if latest else None


def records(root, boot, lines, once, interval=0.25):
    identity, offset, partial = None, 0, b""
    while True:
        path = capture(root, boot)
        try:
            if path is None:
                raise FileNotFoundError("no boot logs in " + str(root))
            with path.open("rb") as stream:
                st = os.fstat(stream.fileno())
                new = path, st.st_dev, st.st_ino
                if identity != new or st.st_size < offset:
                    first = identity is None
                    identity, offset, partial = new, 0, b""
                    if not once:
                        print(f"→ {path}", file=sys.stderr, flush=True)
                    if first and lines is not None:
                        # Use a bounded tail on startup. On rotation show the entire new boot.
                        for row in deque(stream, maxlen=lines):
                            if row.endswith(b"\n") or once:
                                yield row
                            else:
                                partial = row
                        offset = stream.tell()
                stream.seek(offset)
                while True:
                    chunk = stream.read(65536)
                    if not chunk:
                        break
                    offset += len(chunk)
                    rows = (partial + chunk).split(b"\n")
                    partial = rows.pop()
                    yield from rows
                if once:
                    if partial:
                        yield partial
                    return
        except FileNotFoundError:
            if once:
                raise
        time.sleep(interval)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", type=Path, default=OUT, help="capture directory containing pending")
    parser.add_argument("--boot", help="pin a 16-digit BOOT ID instead of following pending")
    parser.add_argument("--once", action="store_true", help="replay and exit")
    parser.add_argument("-n", "--lines", type=int, help="initial raw tail (default 80, all with --once)")
    parser.add_argument("--proc", action="append", default=[], help="FXLOG process, comma-separated or repeated")
    parser.add_argument("--grep", help="case-insensitive regular expression")
    group = parser.add_mutually_exclusive_group()
    group.add_argument("--user", action="store_true", help="FXLOG only")
    group.add_argument("--kernel", action="store_true", help="non-FXLOG only")
    parser.add_argument("--color", choices=("always", "never", "auto"), default="auto")
    args = parser.parse_args()
    if args.boot and not BOOT.fullmatch(args.boot):
        parser.error("invalid boot ID")
    if args.kernel and args.proc:
        parser.error("--proc selects userspace logs")
    if args.lines is not None and args.lines < 0:
        parser.error("--lines must be nonnegative")
    if args.lines is None and not args.once:
        args.lines = 80
    procs = {p.strip().casefold() for value in args.proc for p in value.split(",") if p.strip()}
    try:
        pattern = re.compile(args.grep, re.I) if args.grep else None
    except re.error as error:
        parser.error(str(error))
    color = args.color == "always" or (args.color == "auto" and sys.stdout.isatty() and "NO_COLOR" not in os.environ)
    try:
        for row in records(args.out, args.boot, args.lines, args.once):
            line = row.decode("utf-8", "replace").rstrip("\r\n")
            line = "".join(ch if ch.isprintable() or ch == "\t" else " " for ch in line)
            fx = FX.search(line)
            if (args.user and not fx) or (args.kernel and fx):
                continue
            if procs and (not fx or not fx[1] or fx[1].casefold() not in procs):
                continue
            if pattern and not pattern.search(line):
                continue
            if color:
                code = 31 if ALERT.search(line) else 36 if fx else 37
                line = f"\033[{code}m{line}\033[0m"
            print(line, flush=True)
    except BrokenPipeError:
        with open(os.devnull, "w") as sink:
            os.dup2(sink.fileno(), sys.stdout.fileno())
    except OSError as exc:
        parser.exit(1, f"{exc}\n")
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
