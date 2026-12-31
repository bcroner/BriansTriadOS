#!/usr/bin/env bash
# Kept for scripts that call it: "triados init" does the work.
set -euo pipefail
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
for t in "$here/../build/triados" "$(command -v triados || true)"; do
  if [ -x "$t" ]; then exec "$t" init; fi
done
echo "triados is not built or installed yet; see README.md" >&2
exit 1
