#!/usr/bin/env bash
set -euo pipefail
XNU_ROOT="${XNU_ROOT:-$HOME/Documents/xnu}"
cp "$XNU_ROOT/c35-xnu/loader/board-rmx3511.c" "$XNU_ROOT/uniLoader/board/realme/board-rmx3511.c"
cp "$XNU_ROOT/xnu-12377-hakios/BUILD/obj/mach.development.bcm2837" "$XNU_ROOT/uniLoader/blob/Image"
make -C "$XNU_ROOT/uniLoader" LLVM=1 -j"$(nproc)"
python3 -c "import struct; p=\"$XNU_ROOT/uniLoader/uniLoader\"; b=bytearray(open(p,\"rb\").read()); assert b[56:60]==b\"ARMd\"; struct.pack_into(\"<Q\",b,8,0x80000); open(p+\"_80k\",\"wb\").write(b)"
mkbootimg --header_version 4 --os_version 13.0.0 --os_patch_level 2023-08 --kernel "$XNU_ROOT/uniLoader/uniLoader_80k" --ramdisk "$XNU_ROOT/uniLoader/dummy_ramdisk.gz" --output "$XNU_ROOT/uniLoader/xnu_boot.img"
