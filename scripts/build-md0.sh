#!/usr/bin/env bash
set -euo pipefail
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"
XNU_ROOT="${XNU_ROOT:-$HOME/Documents/xnu}"
OUT="${1:-$REPO_DIR/out/md0.apfs}"

mkdir -p "$(dirname "$OUT")"
XNU_CLANG_DIR="${XNU_CLANG_DIR:-/usr/bin}" \
    "$XNU_ROOT/hakios-xnu-kernel/tools/qemu-root.sh" "$OUT"
truncate -s %16384 "$OUT"
python3 "$SCRIPT_DIR/check_md0.py" "$OUT"
