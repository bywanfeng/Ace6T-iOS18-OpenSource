#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/.."
src=work/board/pinned/UniXNU-ace6t-ios27/board/package
flags=(-I"$src" -Wall -Wextra -O1 -fsanitize=address,undefined)
clang "${flags[@]}" -c "$src/S3910.c" -o builds/objects/s3910-host.o
clang++ "${flags[@]}" -std=c++17 src/host/touch.cpp builds/objects/s3910-host.o -o builds/objects/touch-path
ulimit -c 0
builds/objects/touch-path
