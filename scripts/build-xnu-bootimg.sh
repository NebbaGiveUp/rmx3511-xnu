#!/usr/bin/env bash
set -euo pipefail
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"
XNU_ROOT="${XNU_ROOT:-$HOME/Documents/xnu}"
MD0="${MD0:-$REPO_DIR/out/md0.apfs}"

if [ ! -f "$MD0" ]; then
    "$SCRIPT_DIR/build-md0.sh" "$MD0"
fi
python3 "$SCRIPT_DIR/check_md0.py" "$MD0"

MD0_CRC32="$(python3 -c 'import zlib,sys;print(hex(zlib.crc32(open(sys.argv[1],"rb").read())))' "$MD0")"

cp "$REPO_DIR/loader/board-rmx3511.c" "$XNU_ROOT/uniLoader/board/realme/board-rmx3511.c"
cp "$XNU_ROOT/xnu-12377-hakios/BUILD/obj/mach.development.bcm2837" "$XNU_ROOT/uniLoader/blob/Image"
cp "$MD0" "$XNU_ROOT/uniLoader/blob/ramdisk"
rm -f "$XNU_ROOT/uniLoader/board/realme/board-rmx3511.o"

make -C "$XNU_ROOT/uniLoader" LLVM=1 CFLAGS_KERNEL="-DMD0_CRC32=$MD0_CRC32" -j"$(nproc)"
python3 -c "import struct; p=\"$XNU_ROOT/uniLoader/uniLoader\"; b=bytearray(open(p,\"rb\").read()); assert b[56:60]==b\"ARMd\"; struct.pack_into(\"<Q\",b,8,0x80000); img_sz=struct.unpack_from(\"<Q\",b,16)[0]; struct.pack_into(\"<Q\",b,16,max(img_sz,len(b))); open(p+\"_80k\",\"wb\").write(b)"
mkbootimg --header_version 4 --os_version 13.0.0 --os_patch_level 2023-08 --kernel "$XNU_ROOT/uniLoader/uniLoader_80k" --ramdisk "$XNU_ROOT/uniLoader/dummy_ramdisk.gz" --output "$XNU_ROOT/uniLoader/xnu_boot.img"

python3 "$SCRIPT_DIR/check_bootimg.py" "$XNU_ROOT/uniLoader/xnu_boot.img" "$MD0"
