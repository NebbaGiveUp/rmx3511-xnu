#!/usr/bin/env python3
"""Validate a minimal Stage 4 APFS ramdisk image (md0.apfs)."""

import shutil
import struct
import subprocess
import sys

PAGE_ALIGN = 0x4000
MAX_SIZE = 16 * 1024 * 1024
MH_MAGIC_64 = 0xFEEDFACF
LC_UNIXTHREAD = 0x5
LC_MAIN = 0x80000028


def check_macho_launchd(data: bytes) -> None:
    if len(data) < 32:
        raise AssertionError(f"sbin/launchd too small ({len(data)} bytes)")
    magic, cputype, _, _, ncmds, _, _, _ = struct.unpack_from("<IiiIIIII", data, 0)
    if magic != MH_MAGIC_64:
        raise AssertionError(f"sbin/launchd bad Mach-O magic {magic:#x}")
    if cputype != 0x0100000C:  # CPU_TYPE_ARM64
        raise AssertionError(f"sbin/launchd unexpected cputype {cputype:#x}")

    cmds = set()
    entry_pc = None
    off = 32
    for _ in range(ncmds):
        cmd, cmdsize = struct.unpack_from("<II", data, off)
        cmds.add(cmd)
        if cmd == LC_UNIXTHREAD:
            if cmdsize < 16 + 33 * 8:
                raise AssertionError("LC_UNIXTHREAD truncated")
            entry_pc = struct.unpack_from("<Q", data, off + 16 + 32 * 8)[0]
        off += cmdsize

    if LC_UNIXTHREAD not in cmds:
        raise AssertionError("sbin/launchd missing LC_UNIXTHREAD")
    if LC_MAIN in cmds:
        raise AssertionError("sbin/launchd still has LC_MAIN (run place-kernel.py --program)")
    if not entry_pc:
        raise AssertionError("sbin/launchd LC_UNIXTHREAD PC is 0")


def main() -> int:
    if len(sys.argv) != 2:
        print(f"usage: {sys.argv[0]} MD0_APFS", file=sys.stderr)
        return 2

    img_path = sys.argv[1]
    try:
        data = open(img_path, "rb").read()
    except OSError as exc:
        print(f"FAIL: cannot read {img_path}: {exc}", file=sys.stderr)
        return 1

    size = len(data)
    assert size > 0, "md0.apfs is empty"
    assert size % PAGE_ALIGN == 0, f"size {size:#x} is not a multiple of {PAGE_ALIGN:#x}"
    assert size <= MAX_SIZE, f"size {size} exceeds 16 MiB ({MAX_SIZE})"
    assert data[0x20:0x24] == b"NXSB", f"missing NXSB magic at 0x20: {data[0x20:0x24]!r}"

    sevenz = shutil.which("7z")
    if not sevenz:
        raise AssertionError("7z is required to inspect APFS contents")

    listing = subprocess.check_output([sevenz, "l", "-ba", img_path], text=True)
    for required in ("sbin/launchd", "etc/motd", "dev", "mnt", "tmp"):
        if required not in listing:
            raise AssertionError(f"APFS image missing {required}")

    launchd_bytes = subprocess.check_output([sevenz, "x", "-so", img_path, "sbin/launchd"])
    check_macho_launchd(launchd_bytes)
    print(f"PASS: {img_path} ({size} bytes, NXSB, sbin/launchd LC_UNIXTHREAD valid)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
