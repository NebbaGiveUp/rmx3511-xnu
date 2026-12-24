# Realme C35 (RMX3511) Bare-Metal XNU Port (Ai slop)

## Hardware Profile

| Component | Details |
| --- | --- |
| SoC | Unisoc Tiger T616 (ums9230), 6x Cortex-A55 + 2x Cortex-A75 (ARMv8.2-A, plain arm64) |
| GPU | ARM Mali-G57 MC1 (r0p1, 0x90910010), 614.4 MHz @ 750 mV via DVFS + SC2730 ADI |
| Display | Unisoc dpu_r5p0 (0x31000000), 1080x2408 ARGB8888, triple-buffered page-flipping |
| Boot / PSCI | EL2 boot, PSCI 0.2 via SMC |
| Arch Timer | 26 MHz (Virtual PPI 11, NS Phys PPI 14) |
| Memory / MMU | Native 16 KB page granule (40-bit PA), ~1.9 GB contiguous upper RAM (0x100000000-0x179ffffff) |
| GICv3 | GICD 0x10000000 (128 KiB), GICR 0x10040000 (1 MiB), Mali SPI 92 |
| Framebuffer | 0x9e000000 (1080x2408, 32-bit ARGB8888) |

## Progress

- [x] Stage 1: Bare-metal ARM64 execution and uniLoader register probe
- [x] Stage 2: Plain arm64 XNU kernel build (xnu-12377-hakios) with ums9230/rmx3511 board support
- [x] Stage 3: uniLoader EL2-to-EL1 handoff and Apple DeviceTree boot to kernel_task
- [x] Stage 4A: Minimal APFS md0 rootfs with PID 1 shell prompt
- [x] Stage 4B: PMIC (SC2730) and AP watchdogs disabled (>5 min stable uptime)
- [x] Stage 4B: Persistent ramoops console logging readable via Android pstore
- [x] Stage 4B: 8-core DynamIQ SMP (6x A55 + 2x A75) via <4 GiB PSCI trampoline
- [x] Stage 4B: iPhone10,3 identity and framebuffer pixel-order verification
- [x] Stage 5: Read-only UFSHCI 2.1 storage driver, LUN 0 GPT (77 partitions), and block device access
- [x] Stage 5/6: iOS 16.5 (iPhone10,3) userspace bring-up to interactive SpringBoard
- [x] Stage 6: Hardware input via GPIO/PMIC buttons and Novatek NT36672C SPI touchscreen
- [x] Stage 7A-C: Mali-G57 kernel bring-up (MMU, SPI 92 IRQ, job submission, Panfrost bridge, zero-copy IOSurface writeback)
- [x] Stage 7D: Mesa 25.0.7 Panfrost OpenGL ES 3.1 and hardware-accelerated SpringBoard via libhakios-gl.dylib
- [x] Stage 8A: Unisoc dpu_r5p0 triple-buffered page-flipping and Mali-G57 DVFS scaling (614.4 MHz @ 750 mV)
- [ ] Stage 8B: Direct <4 GiB dpu_r5p0 scanout and kIOSurfaceLockAvoidSync fast-path (in progress: raising scanout hit rate from 50% to 100%)
- [ ] Stage 8C: CPU DVFS unlock (A55: 768 MHz -> 1.82 GHz, A75: 1.23 GHz -> 2.0 GHz)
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
