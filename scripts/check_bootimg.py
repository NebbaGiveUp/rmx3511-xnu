#!/usr/bin/env python3
"""Validate xnu_boot.img (Android bootimg v4) embeds md0.apfs cleanly."""

import struct
import sys

BOOT_MAX = 64 * 1024 * 1024
V4_PAGE_SIZE = 4096
RAMDISK_ALIGN = 0x4000
UNILOADER_BASE = 0x80080000
WCN_MEM_BASE = 0x87000000


def main() -> int:
    if len(sys.argv) != 3:
        print(f"usage: {sys.argv[0]} XNU_BOOT_IMG MD0_APFS", file=sys.stderr)
        return 2

    boot_path, md0_path = sys.argv[1], sys.argv[2]
    boot_data = open(boot_path, "rb").read()
    md0_data = open(md0_path, "rb").read()

    if len(boot_data) > BOOT_MAX:
        print(f"FAIL: {boot_path} size {len(boot_data)} exceeds 64 MiB ({BOOT_MAX})", file=sys.stderr)
        return 1

    if boot_data[:8] != b"ANDROID!":
        print(f"FAIL: {boot_path} missing ANDROID! magic", file=sys.stderr)
        return 1

    kernel_size, ramdisk_size, _os_ver, header_size = struct.unpack_from("<4I", boot_data, 8)
    header_version = struct.unpack_from("<I", boot_data, 40)[0]
    if header_version != 4:
        print(f"FAIL: expected bootimg header_version 4, got {header_version}", file=sys.stderr)
        return 1

    kernel_off = (header_size + V4_PAGE_SIZE - 1) // V4_PAGE_SIZE * V4_PAGE_SIZE
    kernel_blob = boot_data[kernel_off : kernel_off + kernel_size]
    if len(kernel_blob) != kernel_size:
        print("FAIL: truncated kernel blob in boot.img", file=sys.stderr)
        return 1

    if len(kernel_blob) < 64 or kernel_blob[56:60] != b"ARMd":
        print("FAIL: kernel blob missing ARMd header", file=sys.stderr)
        return 1

    text_offset, image_size = struct.unpack_from("<QQ", kernel_blob, 8)
    if text_offset != 0x80000:
        print(f"FAIL: ARM64 text_offset={text_offset:#x}, expected 0x80000", file=sys.stderr)
        return 1
    if image_size < kernel_size:
        print(f"FAIL: ARM64 image_size={image_size:#x} < kernel_size={kernel_size:#x}", file=sys.stderr)
        return 1
    if UNILOADER_BASE + kernel_size >= WCN_MEM_BASE:
        print(
            f"FAIL: uniLoader end {UNILOADER_BASE + kernel_size:#x} reaches wcn-mem ({WCN_MEM_BASE:#x})",
            file=sys.stderr,
        )
        return 1

    idx = kernel_blob.find(md0_data)
    if idx < 0:
        print(f"FAIL: {boot_path} kernel blob does not contain {md0_path}", file=sys.stderr)
        return 1
    if idx % RAMDISK_ALIGN != 0:
        print(f"FAIL: md0.apfs offset {idx:#x} in kernel blob is not {RAMDISK_ALIGN:#x}-aligned", file=sys.stderr)
        return 1

    print(
        f"PASS: {boot_path} ({len(boot_data)} B, kernel={kernel_size:#x}, "
        f"image_size={image_size:#x}, md0@{idx:#x}, ramdisk={ramdisk_size} B)"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
