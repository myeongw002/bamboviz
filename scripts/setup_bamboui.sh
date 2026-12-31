#!/usr/bin/env bash
# Backward-compatible wrapper around scripts/bootstrap.sh.
set -euo pipefail
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
exec "${SCRIPT_DIR}/bootstrap.sh" "$@"
