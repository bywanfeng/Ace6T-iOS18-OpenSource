#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p build/xnu/fileset-reference
src="$PLR_PROJECT_ROOT/port-d74/out/plr110/ios-18.6.2-22G100/plr110_ios18/tree/build/xnu/fileset-reference/mach.release.bcm2837.unstripped.noctf"
test "$(shasum -a 256 "$src" | cut -d' ' -f1)" = "612be90323a0bf505071086849c3280a316a1d0e78a09d33c0a700b9701f818e"
cp "$src" build/xnu/fileset-reference/
meta="$(dirname "$src")/../fileset-reference-lto"
cp "$meta/comparison.json" "$meta/public-kpi.exp" build/xnu/fileset-reference/
