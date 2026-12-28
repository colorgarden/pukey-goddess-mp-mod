#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "$0")/.." && pwd)"
RUNNER="$ROOT_DIR/build/pgmp_scenarios"

if [ ! -x "$RUNNER" ]; then
    echo "ERROR: $RUNNER not found; run ./build.sh first" >&2
    exit 1
fi

exec "$RUNNER" --scenario all "$@"
