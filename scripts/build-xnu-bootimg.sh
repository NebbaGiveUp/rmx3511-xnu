#!/usr/bin/env bash
set -euo pipefail
XNU_ROOT="${XNU_ROOT:-$HOME/Documents/xnu}"
cp "$XNU_ROOT/c35-xnu/loader/board-rmx3511.c" "$XNU_ROOT/uniLoader/board/realme/board-rmx3511.c"
cp "$XNU_ROOT/xnu-12377-hakios/BUILD/obj/mach.development.bcm2837" "$XNU_ROOT/uniLoader/blob/Image"
make -C "$XNU_ROOT/uniLoader" LLVM=1 -j"$(nproc)"
mkbootimg --header_version 4 --kernel "$XNU_ROOT/uniLoader/uniLoader" --ramdisk "$XNU_ROOT/uniLoader/dummy_ramdisk.gz" --output "$XNU_ROOT/uniLoader/xnu_boot.img"
