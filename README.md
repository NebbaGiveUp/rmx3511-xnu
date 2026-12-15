# Realme C35 (RMX3511) Bare-Metal XNU Port

## Hardware Profile
- **SoC:** Unisoc Tiger T616 (`ums9230`), 6x Cortex-A55 + 2x Cortex-A75 (ARMv8.2-A, plain `arm64`)
- **GPU:** ARM Mali-G57 MC1 (`r0p1`, `GPU_ID = 0x90910010`), scaled to `614.4 MHz` @ `750 mV` via GPU DVFS + SC2730 ADI
- **Display Controller:** Unisoc `sprd dpu_r5p0` (`0x31000000`), `1080x2408` 32-bit `ARGB8888`, hardware triple-buffered page-flipping
- **Boot EL:** `EL2` (`CurrentEL = 0x2`)
- **Arch Timer:** `26 MHz` (`CNTFRQ_EL0 = 0x018cba80`), Virtual PPI 11 / NS Phys PPI 14
- **Page Granule:** Native 16 KB supported (`ID_AA64MMFR0 = 0x00101122`, 40-bit PA)
- **GICv3:** `GICD = 0x10000000` (128 KiB), `GICR = 0x10040000` (1 MiB), Mali GPU SPI 92
- **PSCI:** `0.2` via `smc`
- **Framebuffer:** `0x9e000000` (`1080x2408`, 32-bit `ARGB8888`)
- **Upper Contiguous RAM:** `0x100000000 - 0x179ffffff` (~1.9 GB clean window)

## Progress
- [x] Stage 1: Bare-metal ARM64 execution (`sanity.S`) + `uniLoader` hardware register probe
- [x] Stage 2: Plain `arm64` XNU kernel build (`xnu-12377-hakios`) + `ums9230` / `rmx3511` board package
- [x] Stage 3: `uniLoader` EL2->EL1 handoff + Apple DeviceTree boot to `kernel_task`
- [x] Stage 4A: Minimal APFS `md0` root (`out/md0.apfs`), `WIN_SIZE=0x7A000000`, `qemu-init` PID 1 `# ` prompt
- [x] Stage 4B (Task 4): Unisoc PMIC (`sc2730` via ADI) & AP watchdogs disabled in `loader/board-rmx3511.c` (>5 min stable uptime)
- [x] Stage 4B (Task 3): Persistent `ramoops` console logger (`0xfffb0000`, `0x8000`) readable in Android `/sys/fs/pstore/console-ramoops-0`
- [x] Stage 4B (Task 5): 8-core DynamIQ SMP (6x A55 E-cores + 2x A75 P-cores) via `<4 GiB` PSCI `secondary-entry` trampoline (`0x80081000`)
- [x] Stage 4B (Task 6): `iPhone10,3` identity + framebuffer RGB/BGRA pixel-order verification
- [x] Stage 5 (Task 7 Steps 1-3): Standalone read-only UFSHCI 2.1 (`0x20200000`) link reuse, LUN 0 GPT (77 partitions), `/dev/ufs_*` / `/dev/rufs_*`, `boot_a` read-back verified
- [x] Stage 5/6 (Task 7 Steps 4-5 & Task 8): iOS 16.5 (`iPhone10,3`) CLI root -> interactive SpringBoard (`launchd_unsecure_cache=1`, `ipc_legacy=1`, adhoc platform codesigning, pruned `launchd.plist`, `ephemeral-storage`)
- [x] Stage 6 (Task 9): Hardware input (`gpio-keys`/PMIC EIC buttons + Novatek NT36672C SPI3 touchscreen) verified on silicon (`power`/`vol+`/`vol-`, NT36672C `fw_ver=0xa7` `pid=0x5f79`, checksum-verified ESD-filtered multitouch)
- [x] Stage 7A-C (Mali-G57 Kernel Bring-Up): Hardware probe (`GPU_ID=0x90910010`), AS0 MMU (`MEMATTR=0x4C88`), SPI 92 IRQ, JS0/JS1 submission, `BoardGPU.cpp` Panfrost bridge, zero-copy `IOSurface` writeback, and `mali_test` passing
- [x] Stage 7D (Panfrost OpenGL ES 3.1 & SpringBoard Acceleration): Cross-compiled Mesa 25.0.7 Panfrost verified on silicon (Gate D1 `gl_test`), `libhakios-gl.dylib` EGL bridge with worker-thread handoff, zero-copy `IOSurface`-backed textures, `glblit=0` direct render into display IOSurfaces, and L2/D-cache flush deduplication
- [x] Stage 8A (Display & GPU Clocks): Unisoc `sprd dpu_r5p0` hardware triple-buffered page-flipping (`30e3c89`) + Mali-G57 DVFS scaling to `614.4 MHz` @ `750 mV` via SC2730 ADI (`e8e8734`)
- [ ] Stage 8B (Display Scanout & Lock Fast-Path): Direct `<4 GiB` `dpu_r5p0` scanout (`0xC2000000`) + `kIOSurfaceLockAvoidSync` *(in progress: flicker-free `shownReading` sync and `13-23 us` lock copyout verified; bringing scanout hit rate from 50% to 100%)*
- [ ] Stage 8C (CPU Clocks): `APCPU_DVFS` unlock (`6x A55 768 MHz -> 1.82 GHz`, `2x A75 1.23 GHz -> 2.0 GHz`)

## Credits & Upstream Projects

Thanks to everyone who made this possible 

| Project / Repository | Author / Maintainer | Base Commit / Version | Role in This Port |
| --- | --- | --- | --- |
| [oosexgang/hakios-xnu-kernel](https://github.com/oosexgang/hakios-xnu-kernel) | `shimoku74` / HakiOS | `f6255b6` (2026-12-11) | Core HakiOS kernel overlay, patches, `MiniIOMobileFramebuffer`, `MiniIOSurface`, `BoardGPU`, `eagl.c` / `mkeagl.py`, `libmini`, and userland toolchain |
| [apple-oss-distributions/xnu](https://github.com/apple-oss-distributions/xnu) | Apple OSS Distributions | `xnu-12377.121.6` (`ac9718f`) | Upstream Darwin / XNU kernel source overlaid by HakiOS (`7a5024a`) |
| [ivoszbg/uniLoader](https://github.com/ivoszbg/uniLoader) | `ivoszbg` / `SachaTending` | `b562da4` (2026-12-05) | Bare-metal ARM64 EL2->EL1 bootloader and Apple DeviceTree handoff framework |
| [Mesa 3D (Panfrost)](https://gitlab.freedesktop.org/mesa/mesa) | Mesa / Panfrost contributors | `mesa-25.0.7` | Userland OpenGL ES 3.1 / EGL driver (`libEGL`, `libGLESv2`) for ARM Mali-G57 (`r0p1`) |
| [rifsxd/nyx_android_kernel_realme_c35](https://github.com/rifsxd/nyx_android_kernel_realme_c35) | `rifsxd` (Rifat Azad) | `33d42d338` (2025-02-23) | Hardware register and DeviceTree reference for Unisoc `ums9230` (`dpu_r5p0`, SC2730 PMIC/ADI, Novatek NT36672C, GPU DVFS, `APCPU_DVFS`) |
| [TomKing062/spreadtrum_flash](https://github.com/TomKing062/spreadtrum_flash) | `TomKing062` | `2a20240` (2025-07-26) | `spd_dump` flashing tool for Unisoc BROM/FDL `boot_a` flashing and recovery |
"""
