#!/usr/bin/env bash
set -euo pipefail
XNU_ROOT="${XNU_ROOT:-$HOME/Documents/xnu}"
cd "$XNU_ROOT/hakios-xnu-kernel"
exec env TOOLCHAIN=llvm XNU_CLANG_DIR=/usr/bin DARWIN_SDK="$XNU_ROOT/sdks/iPhoneOS16.5.sdk" ./kernel/build.sh -j"$(nproc)" "$@"
