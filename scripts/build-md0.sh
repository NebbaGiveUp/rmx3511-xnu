#!/usr/bin/env bash
set -euo pipefail
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"
XNU_ROOT="${XNU_ROOT:-$HOME/Documents/xnu}"
OUT="${1:-$REPO_DIR/out/md0.apfs}"

mkdir -p "$(dirname "$OUT")"
XNU_CLANG_DIR="${XNU_CLANG_DIR:-/usr/bin}" \
    "$XNU_ROOT/hakios-xnu-kernel/tools/qemu-root.sh" "$OUT"
if [ -f "$REPO_DIR/out/novatek_tm_fw.bin" ] && command -v 7z >/dev/null 2>&1; then
    W="$(mktemp -d)"
    trap 'rm -rf "$W"' EXIT
    7z x -y -o"$W/root" "$OUT" >/dev/null
    mkdir -p "$W/root/dev" "$W/root/mnt" "$W/root/tmp" "$W/root/vendor/firmware"
    cp "$REPO_DIR/out/novatek_tm_fw.bin" "$W/root/vendor/firmware/novatek_tm_fw.bin"
    python3 "$XNU_ROOT/hakios-xnu-kernel/tools/apfs/mkapfs.py" -o "$OUT" Root="$W/root" >/dev/null
fi
truncate -s %16384 "$OUT"
python3 "$SCRIPT_DIR/check_md0.py" "$OUT"
