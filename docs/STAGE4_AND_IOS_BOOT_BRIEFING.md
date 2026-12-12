# Realme C35 (RMX3511 / `ums9230`) — XNU / HakiOS Bring-Up Briefing (Stage 4 & iOS Boot Planning)

**Target Audience:** Claude (Opus 5.5) — for producing a complete, step-by-step execution plan from the current state (`Stackshot Succeeded` at root mount) through Stage 4 (`RAMDisk` / `md0` + PID 1), Darwin/iOS userland boot, and common HakiOS/ARM64-Android bug fixes.

---

## 1. Executive Summary & Current Boot State

- **Device:** Realme C35 (`RMX3511`), SoC **Unisoc Tiger T616 (`ums9230`)**
  - CPU: 6× Cortex-A55 (`MPIDR` `0x000..0x500`) + 2× Cortex-A75 (`MPIDR` `0x600..0x700`), ARMv8.2-A, **plain `arm64` (NO hardware PAC)**.
  - RAM: **4 GB** (`0x80000000 - 0x17ffff000` in live DTB; `androidboot.ddrsize=4096M`).
  - Page granule: Native **16 KB** supported (`ID_AA64MMFR0 = 0x00101122`, 40-bit PA).
  - Boot EL: **`EL2`** (`CurrentEL = 0x2`), arch timer `26 MHz` (`CNTFRQ_EL0 = 0x018cba80`), PSCI `0.2` via `smc`.
- **Current Progress (`c35-xnu` commits `2378d1c`..`df105dc`):**
  1. **Stage 1:** Bare-metal `sanity.S` + `uniLoader` hardware probe verified on phone.
  2. **Stage 2:** Reproducible plain `arm64` XNU kernel (`xnu-12377.121.6` + HakiOS overlay/patches) built with LLVM (`clang` + `ld64.lld` + `place-kernel.py`) and `rmx3511` board/SoC DTS added.
  3. **Stage 3:** `uniLoader` (`board/realme/board-rmx3511.c`) loads Mach-O XNU segments to `PHYS_BASE = 0x100000000`, builds minimal Apple DeviceTree (`ADT`) + NVRAM + `boot_args`, drops `EL2 -> EL1`, and boots XNU via `fastboot flash boot xnu_boot.img`.
  4. **Observed on Phone Screen:** `uniLoader` cyan/green banner passes, XNU verbose console (`-v`) runs through Mach/IOKit/BSD initialization and stops at root mount with a panic whose final visible line on screen is `Stackshot succeeded` (specifically `\n** Stackshot Succeeded ** Bytes Traced %d (Uncompressed %d) **\n` from `osfmk/arm/model_dep.c` during `do_print_all_panic_info()`).
- **Immediate Goal (Stage 4):** Attach a minimal root filesystem (`RAMDisk` / `/dev/md0`) in `/chosen/memory-map` and `boot_args.commandLine` (`rd=md0`) in `board-rmx3511.c` so XNU mounts root and executes PID 1 (`/sbin/launchd`), then progress to full Darwin/iOS boot on RMX3511.

---

## 2. Workspace Layout & Build Artifacts

Root workspace: `/home/nebbagiveup/Documents/xnu/`

| Path | Description |
| --- | --- |
| `c35-xnu/` | Project repo (`HEAD`: `df105dc`). Contains `loader/board-rmx3511.c`, `loader/sanity.S`, `device/rmx3511/{board.dts,soc.dtsi,README.md}`, `scripts/{build-xnu.sh,build-xnu-bootimg.sh}`, `docs/`, `patches/`. |
| `hakios-xnu-kernel/` | HakiOS kernel/userland/tooling repository (xnu-12377 base). Contains `kernel/{overlay,patches,build.sh,assemble.sh,host/llvm/place-kernel.py}`, `arch/arm64/boot/{src/*,dts/rmx3511/*,mkpayload.py,mkidentity.py}`, `arch/arm64/tools/pacstrip.c`, `fs/{apfs,ramfs}`, `tools/apfs/mkapfs.py`, `tools/qemu-root.sh`, `tools/qemu-init/`, `init/`, `lib/libmini/`, `darwin/{tools,userland}`, `userland/`, `components/`, `Documentation/`. |
| `xnu-12377-hakios/` | Assembled XNU git repo (`7a5024a`, tag `assembled` = `xnu-12377.121.6` + HakiOS overlay & 7 topic patches). Built kernel: `BUILD/obj/mach.development.bcm2837` (**18,459,840 bytes**). |
| `xnu-12377-hakios-deps/` | Fetched XNU build dependencies (`mig`, `tcsh`, `unifdef`, `unzbm`, `libdispatch`, `libpthread`, `MacOSX13.3.sdk`, `MacOSX26.5.sdk` DriverKit headers). |
| `uniLoader/` | Bootloader (`HEAD` modified `board/realme/board-rmx3511.c`). Configured with `CONFIG_UMS9230=y`, `CONFIG_REALME_RMX3511=y`, `CONFIG_TEXT_BASE=0x80080000`, `CONFIG_EMBED_LINUX=y`, `CONFIG_KERNEL_PATH="blob/Image"`, `CONFIG_DT_PATH="blob/dtb"`, `CONFIG_RAMDISK_PATH="blob/ramdisk"`. Produces `xnu_boot.img` (~19 MB). |
| `sdks/iPhoneOS16.5.sdk/` | Darwin SDK used by `build-xnu.sh`. |
| `live_c35.dtb`, `live_c35.dts` | Live Android `/sys/firmware/fdt` dump from RMX3511. |
| `iomem.txt`, `cmdline.txt`, `hw_dmesg.txt` | Live `/proc/iomem`, `/proc/cmdline`, and `dmesg` captures from Android on RMX3511. |
| `c35_recover/partition_1797068619.xml` | Full UFS/GPT partition table XML for RMX3511. |
| `uniLoader/uboot.log` | Binary 4 MB U-Boot log dump. |

### Host Tools Verified Installed
- Installed: `clang` (`/usr/bin/clang`), `ld64.lld` (`/usr/bin/ld64.lld`), `mkbootimg` (`/usr/bin/mkbootimg`), `fastboot` (`/usr/bin/fastboot`), `adb` (`/usr/bin/adb`), `dtc` (`/usr/bin/dtc`), `7z` (`/usr/bin/7z`).
- Missing: `qemu-system-aarch64` (not installed yet).

---

## 3. Current Build & Boot Pipeline

### 3.1 Kernel Build (`c35-xnu/scripts/build-xnu.sh`)
```bash
cd "$XNU_ROOT/hakios-xnu-kernel"
exec env TOOLCHAIN=llvm XNU_CLANG_DIR=/usr/bin DARWIN_SDK="$XNU_ROOT/sdks/iPhoneOS16.5.sdk" ./kernel/build.sh -j"$(nproc)" "$@"
```
- **Important note on LLVM linking (`place-kernel.py`):** HakiOS docs (`Documentation/building.md`) warn that `TOOLCHAIN=llvm` (`ld64.lld` + `kernel/host/llvm/place-kernel.py`) had only been tested in QEMU and not on a phone, **however on RMX3511 this exact LLVM-linked kernel already booted on bare metal through Mach/IOKit/BSD up to root mount.**
- **Generated board table (`bsd/dev/board/board_table.h`):**
  - `hakios-xnu-kernel/arch/arm64/boot/dts/rmx3511/` matches `c35-xnu/device/rmx3511/` identically.
  - `rmx3511` row in `board_table.h`:
    - `.name = "rmx3511"`, `.description = "Realme C35 (RMX3511)"`, `.soc = "ums9230"`, `.features = 0`, `.backlight = { .type = HAKIOS_BACKLIGHT_SOFT }`.
- **Mach-O layout of `xnu-12377-hakios/BUILD/obj/mach.development.bcm2837`** (18,459,840 bytes):
  - `__TEXT`: `0xfffffff007004000 .. 0xfffffff0071d4000` (`0x1d0000`)
  - `__DATA_CONST`: `0xfffffff0071d4000 .. 0xfffffff0072fc000` (`0x128000`)
  - `__TEXT_EXEC`: `0xfffffff0072fc000 .. 0xfffffff007ca4000` (`0x9a8000`)
  - `__DATA`: `0xfffffff007ca4000 .. 0xfffffff0081a0000` (`0x4fc000`)
  - `__BOOTDATA`..`__LINKEDIT`: ends at `0xfffffff008640000`
  - `LC_UNIXTHREAD` entry PC: `0xfffffff0075764a8`

### 3.2 Boot Image Packaging (`c35-xnu/scripts/build-xnu-bootimg.sh`)
1. Copies `c35-xnu/loader/board-rmx3511.c` -> `uniLoader/board/realme/board-rmx3511.c`.
2. Copies `xnu-12377-hakios/BUILD/obj/mach.development.bcm2837` -> `uniLoader/blob/Image`.
3. Builds `uniLoader` with `make -C uniLoader LLVM=1 -j$(nproc)` (which embeds `blob/Image`, `blob/dtb` [4096 B], and `blob/ramdisk` [currently 4096 B] directly into the `uniLoader` binary via `arch/aarch64/linker.lds.S`).
4. Patches offset `8` (`image_size` in ARM64 Linux Image header) to `0x80000` (creating `uniLoader_80k` — note: why `0x80000`? U-Boot/bootloader image header size field hack so U-Boot accepts/relocates it cleanly, or check why `uniLoader` loads 19 MB while header claims `0x80000`? Actually U-Boot loads the whole kernel payload from boot.img regardless of `image_size`, or uses `image_size` for BSS clearance check).
5. Packs `mkbootimg --header_version 4 --os_version 13.0.0 --os_patch_level 2023-08 --kernel uniLoader_80k --ramdisk dummy_ramdisk.gz --output xnu_boot.img`.
6. Flashed via `fastboot flash boot xnu_boot.img`.

---

## 4. RMX3511 Hardware Details (from Live Captures)

### 4.1 Memory Map (`live_c35.dts` & `/proc/iomem`)
- Total DRAM: `memory@80000000` = `0x80000000` .. `0x17ffff000` (~4 GB).
- **Lower 2 GB (`0x80000000 .. 0xfff6ffff`) — Heavily Fragmented by Reserved Regions:**
  - `0x80000000 - 0x80001fff`: ddrbist / sysdumpinfo
  - `0x80080000 - 0x82166fff`: Linux kernel / **`uniLoader` load address (`CONFIG_TEXT_BASE = 0x80080000`)**
  - `0x87000000 - 0x877fffff`: `wcn-mem` (8 MB)
  - `0x88000000 - 0x882fffff`: `sp-ddr-mem` (3 MB)
  - `0x89000000 - 0x8e8fffff`: `audiodsp-mem`, `cp-modem` (73 MB), `sipc-mem` (9 MB)
  - `0x94100000 - 0x943fffff`: `audio-mem` (3 MB)
  - `0x9de80000 - 0x9df48fff`: `uboot_log-mem` + reserved
  - `0x9e000000 - 0x9eaaffff`: **`logobuffer` / Framebuffer (`FB_BASE = 0x9e000000`, ~10.7 MB)**
  - `0xa0000000 - 0xa1906fff`: reserved (`CONFIG_RAMDISK_ENTRY=0xa0000000` in `.config`, unused by `board-rmx3511.c`)
  - `0xb0000000 - 0xb245ffff`: `sml-mem` (256 KB) + `tos-mem` (Trusty/TOS, 36 MB)
  - `0xb6000000 - 0xb60fffff`: `tos_shm` (1 MB)
  - *(Clean gap: `0xb6100000 - 0xe37fffff` = **~727 MB**)*
  - `0xe3800000 - 0xeebfffff`: `widevine` (180 MB)
  - `0xf0000000 - 0xf2ffffff`: `cma_share` (48 MB)
  - `0xffa30000 - 0xfffbffff`: `faceid-mem`, `rebootescrow`, `pstore/ramoops` (`0xfff80000`, 256 KB)
- **Upper 2 GB (`0xfff80000 - 0x17fffefff`):**
  - Clean contiguous window documented in `c35-xnu/README.md`: **`0x100000000 - 0x179ffffff` (~1.90 GB)**.
  - **CRITICAL BUG FOUND IN `board-rmx3511.c`:** `iomem.txt` shows reserved blocks at **`0x17ac00000 - 0x17b5fffff`** (10 MB) and **`0x17b7ff000 - 0x17f5fffff`** (~62 MB), plus `0x17f639000 - 0x17fffefff`! Yet `board-rmx3511.c` currently defines `WIN_SIZE = 0x7E000000ULL` (`0x100000000 .. 0x17E000000`), placing `PANIC_LOG_BASE` at `0x17DF00000` — **directly inside the `0x17b7ff000-0x17f5fffff` reserved zone!** `WIN_SIZE` should be lowered to **`0x7A000000ULL`** (`0x100000000 .. 0x17A000000`, `PANIC_LOG_BASE = 0x179F00000`) to match `c35-xnu/README.md` and stay safely below `0x17ac00000`.

### 4.2 Peripherals & Partitions
- **Display:** `lcd_name=lcd_NT36672C_tm_mipi_hd`, `lcd_base=0x9e000000`, `1080x2408` (`2408x1080` portrait), 32-bit `ARGB8888` works via simplefb (`cmdline.txt` mentions `logo_bpix=24`, DPU framebuffer actually accepts 32-bit `ARGB8888` writes at `0x9e000000`).
- **GICv3:** `GICD = 0x10000000` (`0x20000` in live DTB; `0x10000` in ADT), `GICR = 0x10040000` (`0x100000`), **`redistributor-stride = 0x20000`** (8 cores × 128 KB = `0x100000`).
- **CPUs (`live_c35.dts`):**
  - `cpu0..cpu5`: `arm,cortex-a55`, `reg = 0x0, 0x100, 0x200, 0x300, 0x400, 0x500` (`small-core = 1`, `cluster-type = 'E'`).
  - `cpu6..cpu7`: `arm,cortex-a75`, `reg = 0x600, 0x700` (`cluster-type = 'P'`).
  - Enable method: `psci` (`0.2`, `smc`).
- **Timer:** `arm,armv8-timer`, `CNTFRQ_EL0 = 26 MHz`, EL1 virtual timer PPI 27 (`GIC_INTID_VTIMER` in `osfmk/arm64/gic_v3_irq.c`).
- **UARTs:** Unisoc UART (`sprd,ums9230-uart`, `sprd,sc9836-uart`) at `0x200a0000`, `0x200b0000` (`ttyS1`), `0x200c0000`. **Not ARM PL011**, so HakiOS's `pe_serial.c` PL011 driver does not drive it yet.
- **Storage (UFS):** `20200000.ufs` (`ufshci_reg` `0x20200000..0x2020ffff`, `androidboot.boot_devices=soc/soc:ap-apb/20200000.ufs`). SDIO/eMMC controllers at `0x201a0000`, `0x201b0000`, `0x201d0000` (`sprd,sdhci-r11`).
- **Relevant GPT Partitions (`partition_1797068619.xml`):**
  - `boot_a` / `boot_b`: **64 MB** each
  - `vendor_boot_a` / `vendor_boot_b`: **100 MB** each
  - `uboot_log`: 4 MB; `cache`: 100 MB; `my_preload`: 3400 MB; `super`: 8000 MB; `userdata`: `0xffffffff` (rest of UFS).
- **USB:** `musb-hdrc` at `0x64900000`.
- **Touchscreen:** `spi3@20150000` (`sprd,sc9860-spi`) -> `touchscreen@0` (`compatible = "oppo,touchscreen"`, contains Novatek/Himax/Chipone DT properties, `rst-gpio`, `irq-gpio`).
- **Buttons:** `gpio-keys` — Power & VolUp on PMIC/EIC (`0x4b`), VolDown on AP GPIO (`0x71`).
- **PMIC / Watchdog:** `sc2730` on SPI `0x64200000`; Unisoc watchdog at `0x644e0000` (`cmdline.txt`: `androidboot.wdten=e551 androidboot.dswdten=disable`).

---

## 5. How HakiOS XNU Boots Root & Userland (`xnu-12377-hakios` + `hakios-xnu-kernel`)

### 5.1 Kernel Static Region & `/chosen/memory-map/RAMDisk`
1. `osfmk/arm64/arm_vm_init.c` maps `gPhysBase`..`args->topOfKernelData` as the static kernel region (`static_memory_end = phystokv(args->topOfKernelData)`) and sets `first_avail_phys = avail_start = args->topOfKernelData`.
2. **`iokit/bsddev/IOKitBSDInit.cpp` (`IOFindBSDRoot`):**
   - If `rd=mdN` is in boot-args, reduces IOBSD wait from 30s to 0.1s.
   - Looks up `/chosen/memory-map` in IODeviceTree and reads property **`"RAMDisk"`** (16 bytes: `{ uint64_t pa, uint64_t size }`, 4K/16K page-aligned) and optional **`"RAMDisk1"`** (becomes `/dev/md1`).
   - Calls `mdevadd(-1, ml_static_ptovirt(ramdParms[0]) >> 12, (unsigned int)(ramdParms[1] >> 12), 0)`.
   - **CRITICAL CONSTRAINT:** Because `ml_static_ptovirt()` is used and `mdev` accesses the ramdisk in-place via kernel VA, **`RAMDisk` physical memory (`rd_pa .. rd_pa + rd_size`) MUST lie below `boot_args.topOfKernelData`**! Look at HakiOS `arch/arm64/boot/src/run.c`:
     ```
     kern_lo .. kern_hi -> rd_pa .. rd_pa + rd_size -> dt_pa .. dt_pa + 0x10000 -> ba_pa .. ba_pa + 0x4000 (= topOfKernelData)
     ```
3. **Supported Root Filesystems (`xnu-12377-hakios/bsd/vfs/vfs_conf.c` & `config/MASTER.arm64.bcm2837`):**
   - `FILESYS_BASE` = `devfs fifo fs_compression ... bindfs mockfs ramfs apfs`.
   - **HFS+ is NOT compiled into this kernel!**
   - Registered root-capable filesystems in `vfstbllist[]`: **`apfs`** (`apfs_mountroot`, custom HakiOS APFS reader/writer in `bsd/miscfs/apfs/` with `libdeflate` + `libzbitmap`) and **`mockfs`** (fallback).
   - **`ramfs`** (`bsd/miscfs/ramfs/ramfs.c`) is compiled in for read-write `/private/var`, NOT as a `mountroot` filesystem (`vfc_mountroot = NULL`).
   - **Why `Stackshot Succeeded` happened:** Without `rd=md0` and a valid APFS `RAMDisk` in `/chosen/memory-map`, `bsd_init()` fails to mount root (or falls through to `mockfs`, where `bsd_rooted_ramdisk()` is false -> `VNOP_IOCTL(rootvnode, FSIOC_KERNEL_ROOTAUTH, ...)` panics with `"rootvp not authenticated after mounting"`, or `load_init_program` panics finding `/sbin/launchd`), triggering `Debugger` -> `do_print_all_panic_info()` -> `** Stackshot Succeeded **`.

### 5.2 HakiOS APFS Image Tooling (`hakios-xnu-kernel`)
- **`tools/apfs/mkapfs.py`:** Pure Python APFS container builder (`mkapfs.py -o OUT.img [-z] NAME=DIR ...`). Supports uncompressed or `-z` (64 KB zlib decmpfs type 3/4) read-only volumes, readable directly by `bsd/miscfs/apfs/`.
- **Minimal Stage 4 Root (`tools/qemu-root.sh` + `tools/qemu-init/`):**
  - Compiles `tools/qemu-init/*.c` as a freestanding `arm64-apple-darwin` static binary (`ld64.lld -arch arm64 -platform_version 2 16.5 16.5 -e _start -no_adhoc_codesign -no_fixup_chains`), runs `kernel/host/llvm/place-kernel.py --program` to convert `LC_MAIN` -> `LC_UNIXTHREAD`, installs it at `/sbin/launchd`, creates `/dev`, `/etc/motd`, `/mnt`, `/tmp`, and packs an APFS image with `mkapfs.py`.
  - Runs XNU sysctl checks, filesystem tests, fork/exec/pipe tests, and an interactive console shell.
- **Full iOS/Darwin Userland Boot (`darwin/tools/`, `darwin/userland/`, `init/`):**
  - `stage0` (`init/stage0.c`, placed at `/sbin/launchd` in system volume) mounts `/dev/md1` (or flash) on `/hakios` and execs `/hakios/sbin/init`.
  - `init` (`init/init.c`) mounts `ramfs` on `/private/var`, populates `/private/var` from `var.skel`, mounts `bindfs` overlays if needed, optionally switches root (`kern.hakios_switch_root` for `root_apfs=`), runs `etc/rc` -> `exec /sbin/launchd.darwin`.
  - `darwin/tools/mkimage26.py` + `darwin/userland/{inj26.sh,root26-darwin.sh}` + `arch/arm64/tools/pacstrip.c` + `darwin/tools/fips26.py`:
    - Rewrites `arm64e` Mach-Os and `dyld_shared_cache_arm64e*` (`pacstrip`) to strip PAC instructions for non-PAC ARMv8.2 cores and recomputes CodeDirectory hashes (`CS_ADHOC` so `miniamfi` grants platform-binary status).
    - Patches corecrypto FIPS HMAC (`fips26.py`).
    - Builds injected dylibs (`libhakios.dylib`, `libhakios-sb.dylib`, `libhakios-backlight.dylib`, `libhakios-poster.dylib`, etc.) inserted via `kern.exec_inject` (`etc/inject.conf`).

---

## 6. Critical Bugs, Mismatches & Architectural Constraints Spotted in Current RMX3511 Code

1. **`WIN_SIZE` Overlaps Reserved Memory (`board-rmx3511.c`):**
   - Current: `WIN_SIZE = 0x7E000000ULL` (`0x100000000 .. 0x17E000000`, `PANIC_LOG_BASE = 0x17DF00000`).
   - `iomem.txt`: reserved regions at `0x17ac00000-0x17b5fffff` and `0x17b7ff000-0x17f5fffff`.
   - Fix: Change `WIN_SIZE` to `0x7A000000ULL` (`0x100000000 .. 0x17A000000`).

2. **`uniLoader` `blob/ramdisk` Wiring & `0x80000` Header Patch:**
   - `uniLoader/arch/aarch64/linker.lds.S` already embeds `CONFIG_RAMDISK_PATH="blob/ramdisk"` at linker symbols `ramdisk` and `ramdisk_size = SIZEOF(.ramdisk)`.
   - `board-rmx3511.c` does NOT yet reference `ramdisk`/`ramdisk_size`, copy the ramdisk to `rd_pa = kern_hi` (page-aligned to `0x4000`), shift `dt_pa = rd_pa + rd_size`, write `/chosen/memory-map/RAMDisk` (`{ rd_pa, rd_size }`), or pass `rd=md0` in `ba->commandLine`.
   - Note: `build-xnu-bootimg.sh` patches `uniLoader` offset 8 (`image_size`) to `0x80000`. Verify whether U-Boot copies the full `uniLoader` + embedded `Image` + `ramdisk` when `uniLoader` grows from 19 MB to 25–60 MB (or if `uniLoader_80k` relies on U-Boot reading the `boot.img` `kernel_size` header field rather than the ARM64 Linux header's `image_size`!). Note also `uniLoader.gz` (`xnu_boot_gz.img`) exists in `uniLoader/` (~6.6 MB compressed), which may allow larger payloads inside `boot_a` (64 MB) if U-Boot decompresses gzipped kernels.

3. **Apple DeviceTree Identity Mismatches (`board-rmx3511.c` lines 429–504):**
   - Currently `board-rmx3511.c` sets:
     - `/device-tree/compatible = "rmx3511\0AppleARM"`
     - `/device-tree/model = "RMX3511"` (causes `GenericARMPE::getMachineName()` -> `hw.machine = "RMX3511"` instead of `"iPhone12,1"` or `"iPhone10,3"`! `GenericARMPE.cpp` explicitly warns `hw.machine` must start with `"iPhone"` for CoreFoundation/MobileGestalt/SpringBoard!)
     - `/chosen/display-size = {1080, 2408}`, `/chosen/display-scale = 3`, `/product/product-name = "RMX3511"` (causes `MiniIOMobileFramebuffer` to report an unknown screen class to MobileGestalt; HakiOS expects an iPhone identity from `mkidentity.py` / `identity.h` and scales it to the `1080x2408` physical panel).
     - Note: `bsd/dev/board/board.c` identifies the hardware via `/chosen/darwin-board = "rmx3511"`, so changing `/device-tree/model` and `/product/*` to an iPhone identity does NOT break `rmx3511` board matching.

4. **THE 4 GB RAM & 64 MB `boot_a` BOTTLENECK FOR FULL iOS BOOT (Biggest Architecture Decision):**
   - Per `Documentation/ram-budget.md` & `darwin26-boot.md`:
     - Pruned Darwin 26/27 `system.apfs` is **~3.0 – 4.2 GB**.
     - Pruned Darwin 16.5 `system.apfs` is **~2.55 GB**.
   - On RMX3511:
     - `boot_a` partition is **64 MB** (`vendor_boot_a` is **100 MB**).
     - Upper contiguous RAM window (`0x100000000..0x17A000000`) is only **~1.90 GB**!
     - Even adding the largest lower-RAM gap (`0xb6100000..0xe3800000`, ~727 MB) gives < 2.65 GB non-contiguous RAM, leaving almost zero free RAM for XNU + dyld shared cache decompression + SpringBoard!
   - **Conclusion:** Full iOS / Darwin GUI on RMX3511 **cannot** be booted purely as an embedded `boot.img` ramdisk or solely inside upper RAM. We need a clear strategy from Claude for:
     - **Stage 4 (now):** Small APFS `md0` ramdisk (< 10–30 MB) embedded in `uniLoader` (`boot_a` 64 MB) -> verify root mount, `apfs`, `/dev/console`, `tools/qemu-init` shell, fork/exec, memory, and SMP.
     - **Stage 5 (minimal Darwin userland):** `mkimage26.py --min` or ultra-trimmed Darwin CLI (`dyld` + `launchd` + `sh` + `libSystem` — how small can a minimal dyld-cache or uncached Darwin 16.5/26/27 root be, or can `system.apfs` live on flash/UFS?).
     - **Stage 6 (full iOS / SpringBoard):** Using RMX3511's **UFS (`0x20200000`, JESD223 UFSHCI)** — e.g., porting/adapting `bsd/dev/board/ufshc.c` (or U-Boot block shim / SD card `sdhci@201d0000`) to read a `darwin` partition on UFS (`super`/`my_preload`/`userdata`) with `root_apfs=` and `flashboot.apfs` as `md0`!

5. **SMP & GICv3 Bring-Up (`cpus=8`):**
   - Currently `board-rmx3511.c` only emits `cpu0` in `/cpus` and passes `cpus=1`.
   - `live_c35.dts` specifies `redistributor-stride = <0x00 0x20000>` on `/arm-io/gic` and MPIDRs `0x000..0x500` (A55, `'E'`) + `0x600..0x700` (A75, `'P'`). `board-rmx3511.c` needs `cpu0..cpu7` (`state="running"` on boot core, `"waiting"` on others) and `redistributor-stride` in `/arm-io/gic` before testing `cpus=8`.

6. **Logging, Watchdog, & Input Without HakiOS Resident UEFI:**
   - Because RMX3511 boots via U-Boot -> `uniLoader` (not HakiOS's resident Mu-Silicium UEFI + `loader_return.c`), there is **no `XNULDRST` log return channel** and **no PL011 UART driver** for Unisoc `0x200b0000`.
   - Once `-v` is disabled or `backboardd`/`SpringBoard` takes over the framebuffer, logs disappear unless we add:
     - either a minimal Unisoc UART (`0x200b0000`) driver in `pe_serial.c` / `loader_log_putc`, OR
     - persistent `ramoops` (`0xfff80000`, survives warm reboot back to Android!), OR
     - USB (`musb@64900000`) / Wi-Fi / on-screen console overlay.
   - Check Unisoc hardware watchdog (`0x644e0000`, `androidboot.wdten=e551`) to ensure it doesn't silently reset the phone ~30–60s into boot.
   - Input: RMX3511 uses `oppo,touchscreen` on `spi3@20150000` (likely Novatek NT36672C given `lcd_NT36672C` and `novatek,swrst-n8-addr` in `live_c35.dts`) and `gpio-keys` on SC2730/AP GPIO, so `/dev/hakios-touch` will need a Unisoc SPI/GPIO touch+button driver (or `rwtouch`/USB HID) for interaction.

---

## 7. What We Need From Claude (Opus 5.5)

Please provide a complete, concrete, phased implementation plan covering:
1. **Stage 4A — Minimal APFS `md0` Ramdisk & PID 1 Boot (Immediate Next Step):**
   - Exact build script for a minimal APFS `md0` image (using `hakios-xnu-kernel/tools/apfs/mkapfs.py` + `tools/qemu-init` or `libmini` init, compiled with `clang` + `ld64.lld` + `place-kernel.py --program`).
   - Exact C edits to `c35-xnu/loader/board-rmx3511.c` (`WIN_SIZE = 0x7A000000`, embedding `ramdisk`/`ramdisk_size`, placing `rd_pa = kern_hi`, placing `dt_pa` after `rd_pa + rd_size`, populating `/chosen/memory-map/RAMDisk`, adding `rd=md0` to `commandLine`, cache flush) and `build-xnu-bootimg.sh` (plus verifying `uniLoader` size/header limits).
   - What success looks like on the RMX3511 screen (`BSD root: md0`, `qemu-init` checks passing).
2. **Stage 4B — Fixing Common HakiOS / XNU Bring-Up Bugs on RMX3511:**
   - SMP (`cpu0..cpu7` in ADT, GICv3 `redistributor-stride`, PSCI `CPU_ON` quirks on Unisoc T616).
   - Watchdog (`0x644e0000`) & logging (`ramoops` at `0xfff80000` vs Unisoc UART `0x200b0000` vs framebuffer).
   - DeviceTree identity (`iPhone12,1` / `iPhone10,3` via `mkidentity.py`), `boot-epoch`, `manifest-properties`, `MiniIOMobileFramebuffer` resolution/pixel format (`ARGB8888` vs `BGRA8888` color swap check!).
3. **Stage 5 & 6 — Booting Full iOS (Darwin 16.5 or Darwin 26/27) on 4 GB RMX3511:**
   - Recommended IPSW version (iOS 16.5 vs 26/27 for 4 GB non-PAC ARMv8.2 + software rendering).
   - How to overcome the 1.9 GB RAM window / 64 MB `boot_a` limit (e.g., native UFSHCI `0x20200000` driver in `bsd/dev/board/ufshc.c` reading a GPT `darwin` partition on UFS vs SD card `sdhci` vs `fastboot boot` + split RAM, and exact `stage0` + `root_apfs=` flow).
   - Handling common Darwin userland blockers (`pacstrip`, `fips26.py`, `CS_ADHOC` / `miniamfi`, `launchd_unsecure_cache=1`, `rd=md0` hiding, `persona.kb`, `libEDR` / `ScreenTimeAgent` / watchdogs, `libhakios-sb` activation/setup bypass).
   - Roadmap for RMX3511 touch (`spi3@20150000` NT36672C) and buttons (`gpio-keys`).
