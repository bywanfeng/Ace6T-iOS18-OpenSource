#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Exercise the silent PLR audio observer. All clocks, messages and heaps are fixtures."""
import argparse
import ast
import errno
import hashlib
import os
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True
HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
DEVICE = ROOT / "port-full74/device"
sys.path.insert(0, str(ROOT / "work/full74"))
import plrlogprivacy as wire
from plrprogress import DeviceProgress

PINS = {
    "Ace6tAdsp.cpp": "ba0602145d837adef8ba612ecdb0abd96584b6b3f55eb1faa2855fc2cc4db0f0",
    "Ace6tSmemBus.h": "c00740849a118a164104ef4c4c31560dc489d3fe1f14855926dd0c2e75354823",
    "Adsp/QcomGlink.c": "b58255d47f1bc460d0aef2ac20a1ce0109d7e428f618414a7f806d1d278f070c",
    "Adsp/QcomGlink.h": "e0e79c5a5c82ec92f89e5c383d3db38d1b15a4ad62d3f8e038554eed6209451e",
    "Adsp/ShengGpr.c": "c4f498f07e2cb601b593e64a8d32474a21d6a87375618e1a67b99d52c5d3160e",
    "Adsp/ShengGpr.h": "84ddc4b4e58d7ef0e4c26da1e6c309f5673625f23727a18a831ea8b79ab8e72b",
    "Adsp/QcomSmem.c": "4e9eb0ee22458dad30e1fcb7edb74a9d762222aff0623a6d5b85fb4a6e08bd03",
    "Adsp/QcomSmem.h": "f2a25e807bfa0556f2ec19258d8b2f47782acdc5fe1d9bdab23ecbb9f948ae37",
}


def run(tmp, *cmd, **kw):
    return subprocess.run(cmd, check=True, cwd=tmp, timeout=60, **kw)


def part(source, start, stop):
    pos = source.index(start)
    return source[pos:source.index(stop, pos)]


def portable(tmp):
    # The production adapter emits these exact functions into Ace6tAdsp.cpp.
    source = (DEVICE / "scripts/plr_audio.py").read_text()
    blocks = [ast.literal_eval(node.args[2]) for node in ast.walk(ast.parse(source))
              if isinstance(node, ast.Call) and isinstance(node.func, ast.Name)
              and node.func.id == "cut" and len(node.args) == 3
              and [ast.literal_eval(arg) for arg in node.args[:2]]
              == ["void rpcTrace(", "uint64_t scmNow(void *)"]]
    assert len(blocks) == 1
    (tmp / "checks.inc").write_text(part(blocks[0], "bool plrSpfSent,", "int prepareApm("))
    binary = tmp / "host"
    run(tmp, *shlex.split(os.getenv("CXX", "c++")), "-std=c++17", "-Wall", "-Wextra", "-Werror",
        "-O1", "-I", tmp, "-I", DEVICE / "package", HERE / "test-audio.cpp", "-o", binary)
    run(tmp, binary)


def replay(rows):
    # Exercise both the local stream and the validated diagnostic record path.
    raw = b"\n".join(rows) + b"\n"
    for local in (False, True):
        reader = wire.Filter(local_ui=local)
        data = b"".join(reader.push(raw[i:i+7]) for i in range(0, len(raw), 7)) + reader.finish()
        assert data == raw and not reader.masked, (local, rows)
    progress = DeviceProgress()
    for row in rows:
        assert wire.ui_metric(row), row
        progress.feed(row)
    d = progress.audio
    assert d["playback"] == "unverified" and not (d["assign"] or d["play"] or d["audio_dma"])
    return d


def compatibility():
    def record(apm=0, rpc=5, elapsed=0, polls=1, rc=45, phase=2):
        return (f"PLR audio v1 phase={phase} apm={apm} rpc={rpc} heap=7 pool4m=0 "
                f"wait_ms={elapsed} polls={polls} rc={rc} assign=0 audio_dma=0 play=0").encode()
    # Fixed Darwin diagnostic codes, independent of the host errno constants.
    pending = record(rpc=7, polls=0, rc=36, phase=1)
    assert replay([pending])["rpc_status"] == "pending"
    for error in (-4, -6):
        failed = record(apm=error, rpc=6, polls=0, rc=error)
        d = replay([failed])
        assert d["rpc_status"] == "apm_failed" and d["rc"] == error
    late = record(elapsed=3095, polls=600)
    d = replay([pending, late])
    assert d["rpc_status"] == "channel_up" and d["was_late"] and "apm_detail" not in d
    early = record(rpc=4, elapsed=2995, polls=600, rc=60)
    d = replay([early])
    assert d["short_budget"] and not d["was_late"]
    detail = (b"PLR apm v1 step=5 ms=3110 sent=1 answers=1 errors=0 timeouts=0 ignored=0 "
              b"mismatch=0 lost=0 broken=0 tx40=4 dxewin=1 late=2 last=1")
    timeout = record(rpc=4, elapsed=3095, polls=599, rc=60)
    d = replay([pending, detail, timeout])
    assert d["was_late"] and d["apm_detail"]["late"] == 2 and d["rpc_status"] == "timeout"
    assert "apm_detail" not in replay([detail, timeout, record()])
    assert "apm_detail" not in replay([detail, pending, record()])
    assert replay([record(elapsed=3000, polls=601)])["was_late"] is False
    invalid = [failed.replace(b"-6", s) for s in (b"-99", b"-5", b"-06", b"+6", b"-0")]
    invalid += [failed.replace(b"rc=-6", b"rc=-4"), failed.replace(b"polls=0", b"polls=1"),
                record(polls=602), record().replace(b"play=0", b"play=1"),
                detail.replace(b"sent=1", b"sent=0"), detail.replace(b"late=2", b"late=4"),
                b"FXLOG message " + late, b"FXUI v2 " + late]
    progress = DeviceProgress()
    for row in invalid:
        assert not wire.ui_metric(row), row
        progress.feed(row)
    assert not progress.audio and progress.apm_detail is None
    print("PASS R60 compatible records, signed SMEM errors, early and late waits, 7-byte chunks")


def local(tmp):
    deps = Path(os.environ.get("PLR_AUDIO_DEPS", ROOT)).resolve()
    board = deps / "work/board/pinned/UniXNU-ace6t-ios27/board/package"
    nuwa = deps / "work/ios18/nuwa/package"
    for key, expected in PINS.items():
        path = board / key
        if not path.is_file() or hashlib.sha256(path.read_bytes()).hexdigest() != expected:
            raise SystemExit("Missing or unpinned board source: " + key)
    if not nuwa.is_dir():
        raise SystemExit("Missing local Nuwa package")
    view = tmp / "view"
    for path, source in (("port-full74/device", DEVICE), ("work/ios18/nuwa/package", nuwa)):
        link = view / path
        link.parent.mkdir(parents=True, exist_ok=True)
        link.symlink_to(source, target_is_directory=True)
    stage = tmp / "stage"
    env = dict(os.environ, PLR_PROJECT_ROOT=str(view), PLR_MPSS_CLIENT="0")
    run(tmp, sys.executable, "-B", DEVICE / "scripts/plr_peripherals.py", "--stage-only",
        stage, "--ace", board, env=env, stdout=subprocess.DEVNULL)
    for name in ("IOKit/IOLib.h", "kern/clock.h", "pexpert/pexpert.h"):
        (tmp / name).parent.mkdir(parents=True, exist_ok=True)
        (tmp / name).touch()
    bus = (board / "Ace6tSmemBus.h").read_text()
    (tmp / "smem.inc").write_text(bus[bus.index("class Ace6tSmemBus {"):])
    adsp = (stage / "Ace6tAdsp.cpp").read_text()
    selected = "".join(part(adsp, start, stop) for start, stop in (
        ("constexpr uint32_t kLpAssClient", "constexpr uint32_t kReady"),
        ("enum Field : unsigned {", "enum StartupField : unsigned {"),
        ("template <typename Poll>\n", "struct AdspSmp2p {"),
        ("QcomGlink link;", "enum SpeakerField : unsigned {"),
        ("// No FastRPC transactions.", "uint64_t scmNow(void *)")))
    for forbidden in ("Sm8750Scm", "readAudioModule", "probeAmplifiers", "assign(true)",
                      "dma.open(", "rpc.start(", "Ace6tAudioDma", "probeTfaRpc("):
        assert forbidden not in selected
    assert (tmp / "checks.inc").read_text() in selected
    (tmp / "observe.inc").write_text(selected)
    flags = ["-O1", "-Wall", "-Wextra", "-Werror", "-fsanitize=address,undefined",
             "-fno-sanitize-recover=all", "-I", tmp, "-I", stage, "-I", board]
    objects = []
    for src in (board / "Adsp/QcomGlink.c", board / "Adsp/QcomSmem.c",
                board / "Adsp/ShengGpr.c", stage / "QcomQrtr.c"):
        obj = tmp / (src.stem + ".o")
        run(tmp, "clang", "-std=c11", *flags, "-c", src, "-o", obj)
        objects.append(obj)
    binary = tmp / "link"
    run(tmp, "clang++", "-std=c++17", *flags, HERE / "test-audio-link.cpp", *objects, "-o", binary)

    def check(name, **expected):
        raw = run(tmp, binary, name, capture_output=True).stdout.splitlines()
        assert raw[-1].endswith(b"rpc_bytes=0")
        d = replay(raw[:-1])
        assert d["phase"] == 2 and "apm_detail" in d, name
        for key, value in expected.items():
            assert d.get(key, d["apm_detail"].get(key)) == value, (name, key, d)
        assert name not in completed
        completed.add(name)

    completed = set()
    check("healthy", step=5, answers=1, rpc=5, rc=errno.ENOTSUP, dxewin=1, tx40=4)
    check("zero_heap", heap=3, rc=errno.EINVAL, dxewin=0)
    check("outside_heap", heap=7, dxewin=0)
    check("wrong_size", heap=4, dxewin=0, rc=errno.EINVAL)
    check("missing_heap", heap=1, rc=errno.ENOENT)
    check("no_map", heap=0, rc=errno.ENOENT)
    check("not_requested", rpc=0)
    check("ineligible", rpc=1)
    check("late_rpc", wait_ms=55, rpc=5)
    for k in ("never_rpc", "both_passive", "distant"):
        check(k, wait_ms=3000, rpc=4, polls=601, rc=errno.ETIMEDOUT)
    for k in ("wrong_dst", "wrong_src"):
        check(k, mismatch=3, apm=errno.ETIMEDOUT, rpc=6, answers=0)
    check("stale", ignored=3, apm=errno.ETIMEDOUT)
    check("basic_error", errors=3, timeouts=0, last=19, apm=errno.EPROTO)
    check("not_ready", answers=3, timeouts=0, last=0, apm=errno.EAGAIN)
    check("no_reply", answers=0, timeouts=3, apm=errno.ETIMEDOUT)
    check("no_service", step=2, ms=2500, apm=errno.ETIMEDOUT)
    check("busy", step=1, ms=10, apm=errno.ETIMEDOUT)
    check("broken_before", step=2, ms=5, broken=1, apm=errno.EPIPE)
    check("broken_rpc", rpc=3, rc=errno.EPIPE)
    check("broken_after", step=4, broken=1, apm=errno.EPIPE)
    check("smem_full", step=1, apm=-6, rc=-6)
    check("smem_corrupt", step=1, apm=-4, rc=-4)
    check("oversleep", rpc=4, wait_ms=3095, late=2, was_late=True)
    check("boundary", rpc=5, wait_ms=3000, late=0, was_late=False)
    check("reconnected", apm=errno.EPIPE, lost=1)
    for k in ("empty_intent", "silent_intent"):
        check(k, rpc=5, tx40=0)
    check("no_intent", step=3, sent=0, apm=errno.ETIMEDOUT)
    check("oversleep_apm", step=2, apm=errno.ETIMEDOUT, late=1, was_late=True)
    check("frozen", rpc=4, polls=600, wait_ms=0)
    print(f"PASS {len(completed)} synthetic GLINK fixtures, pinned codecs, ASan/UBSan, zero RPC payloads")


if __name__ == "__main__":
    if not __debug__:
        raise SystemExit("Python assertions must be enabled")
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--local", action="store_true", help="use local pinned sources and clang sanitizers")
    options = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="plr-audio-") as directory:
        tmp = Path(directory).resolve()
        os.environ.update(TMPDIR=str(tmp), CLANG_MODULE_CACHE_PATH=str(tmp / "cache"))
        portable(tmp)
        compatibility()
        if options.local:
            local(tmp)
