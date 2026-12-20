#!/bin/bash
set -euo pipefail
umask 077
cd "$(dirname "$0")"
bash loader.sh
python3 -B mu.py
bash compile.sh >compile.log 2>&1 || { grep -E -i 'error[: ]|fatal' logs/build.log | tail -10 | cut -c1-236;tail -8 compile.log;exit 1; }
tail -5 compile.log
python3 -B pack.py
