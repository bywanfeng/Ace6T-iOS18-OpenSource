#!/bin/bash
set -euo pipefail
umask 077
cd "$(dirname "$0")/../../port-full74"
for task in build verify verify-collection check-layout loader; do
  echo "$task"
  python3 -B "$task.py" > "$task.log" 2>&1 || { tail -12 "$task.log" | cut -c1-195;exit 1; }
done
