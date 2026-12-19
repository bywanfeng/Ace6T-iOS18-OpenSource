#!/bin/bash
# Offline only. Reopen level-15 inputs or create separate new archives.
set -euo pipefail
cd "$(dirname "$0")/.."
umask 077
ulimit -c 0
export PYTHONDONTWRITEBYTECODE=1 GIT_NO_LAZY_FETCH=1 GIT_ALLOW_PROTOCOL=file
python3 scripts/pack-compact.py
python3 scripts/make-root-plan.py --compact
python3 scripts/build-storage-bcm.py --compact
bash scripts/test-segments.sh --compact
bash scripts/test-staging.sh --compact
python3 scripts/placement.py --compact
