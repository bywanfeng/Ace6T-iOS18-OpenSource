#!/bin/bash
set -eu
cd "$(dirname "$0")/.."
while [ ! -e "packages/iPhone14,3_18.6.2_22G100_Restore.ipsw" ]; do
  if grep -q '^Traceback' work/ipsw-net.log; then echo 'Download interrupted'; exit 1; fi
  sleep 3
done
/usr/bin/sandbox-exec -p '(version 1)(allow default)(deny network*)' "$PWD/work/venv/bin/python" -u scripts/inspect_apple.py
