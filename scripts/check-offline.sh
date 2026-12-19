#!/bin/bash
# File checks only. Deny network and filesystem writes; stdout may be redirected by the caller.
set -euo pipefail
cd "$(dirname "$0")/.."
export PYTHONDONTWRITEBYTECODE=1
exec /usr/bin/sandbox-exec -p '(version 1)(allow default)(deny network*)(deny file-write*)' "$(command -v python3)" -u -B scripts/check-project.py "$@"
