# RMX3511 (Realme C35) Mali-G57 GPU Bring-Up Prompt for Gemini 4 Neon

We are porting XNU (`xnu-12377-hakios`, plain `arm64`, `mach.development.bcm2837`, based on `hakios`) to Realme C35 (`RMX3511`, Unisoc Tiger T616 / `ums9230`) in `/home/nebbagiveup/Documents/xnu/c35-xnu` (currently at commit `2452ae9` on `main`), running iOS 16.5 (`20F66` / `iPhone10,3`) from UFS LUN 0 + `md0.apfs` (`4 MB`) inside `xnu_boot.img` (`boot_a`).

## What Already Works on Hardware
- `uniLoader` (`loader/board-rmx3511.c`, EL2->EL1 handoff, 16 KB pages, `WIN_SIZE=0x7A000000` at `PHYS_BASE=0x100000000`, `FB_BASE=0x9E000000` `1080x2408` ARGB8888 `simplefb`, GICv3 `GICD=0x10000000`, `GICR=0x10040000`, 8-core PSCI SMP, `ramoops` `0xfffb0000`/`0x8000`).
- Stand-alone read-only UFSHCI 2.1 (`0x20200000`), `launchd`, `SpringBoard`, `backboardd`, apps (`Settings`, `Calendar`, screenshots), hardware buttons (`power`, `vol+`, `vol-`), and Novatek `NT36672C` SPI3 touchscreen (`bsd/dev/board/rmx3511_input.c`).
- Current boot-args: `debug=0x8 -v rd=md0 ipc_legacy=1 launchd_unsecure_cache=1`.
- Currently, `backboardd` (`CA::WindowServer::EAGLServer`) renders purely on CPU via `MiniIOMobileFramebuffer.cpp` (`fb_double=0`).

## Target GPU Hardware (Verified from RisingOS & `live_c35.dts`)
- **GPU:** ARM **Mali-G57 MP1** (`1 core`, `r0p1`, GPU ID `0x9091`, Valhall architecture, Job Manager `JOB`/`MMU`/`GPU`, no external SoC IOMMU attached in DT — uses Mali's built-in MMU).
- **Android driver on RisingOS:** `/vendor/lib/modules/mali_kbase.ko` (`compatible = "sprd,mali-natt"`).
- **Device Tree (`gpu@23100000` in `/home/nebbagiveup/Documents/xnu/live_c35.dts`):**
  - Registers: `0x23100000` (size `0x100000`)
  - Shared GIC SPI interrupt (`JOB`, `MMU`, `GPU`): `0x3c` (`SPI 60`, INTID `92`, level-high `0x04`)
  - Power / force-shutdown: `pmu_apb_regs` `0x64020000` (`top-force-shutdown = <0x0f 0x2c4 0x2000000>`)
  - Regulator: `vddgpu` (`DCDC_GPU` on SC2730/SC2731 PMIC, marked `regulator-always-on`)
  - Syscons: `gpu_apb_regs` (`0x23000000`, size `0x3000`), `gpu_dvfs_apb_regs` (`0x23014000`, size `0x3000`), `topdvfs_controller` (`0x64014000`, size `0x4000`)
  - Operating points (`5` OPPs): `384 MHz` (`0x5dc00`), `512 MHz` (`0x7d000`), `614.4 MHz` (`0x96000`), `768 MHz` (`0xbb800`), `850 MHz` (`0xcf850`).

## Existing `hakios` GPU / GL Stack in Tree
- Kernel: `xnu-12377-hakios/bsd/dev/board/adreno.c` + `xnu-12377-hakios/iokit/Kernel/BoardGPU.cpp` (`HakiosGPU` `IOUserClient`, currently hardcoded to Qualcomm Adreno A6xx + `msm` DRM IOCTLs).
- Userland GL shim: `hakios-xnu-kernel/userland/userland/src/eagl.c` (`libhakios-gl.dylib` hooking `EAGLContext` API 3 for iOS 16.5 `backboardd`) + `src/gl_osmesa.c` (`OSMesa` off-screen + `OES_EGL_image` from `IOSurface`, built in `userland/userland/build.sh` with `GL=1`).
- Note: `hakios-xnu-kernel/components/metal/` is not present in our local checkout, and `boot_a` embeds `md0.apfs` (`xnu_boot.img` is currently `23.2 MB`, so a ~15 MB `libOSMesa.8.dylib` may also need consideration for `boot_a` size limits or loading from UFS).

## Constraints
- **Never** format, mount writable, or risk RisingOS `userdata` (`/dev/block/sda77`) or `my_preload` (`/dev/block/sda48`). Everything must remain reversible via `boot_a` / `md0.apfs` (or read-only UFS paths).
- Need a realistic, staged engineering plan to bring up **Mali-G57 (`gpu@23100000`)** hardware rendering for iOS 16.5 `backboardd` (`EAGLContext` / OpenGL ES 3.x via Mesa Panfrost).

## Please Provide a Step-by-Step Plan Covering:
1. **Stage A — Kernel Mali Power, Clocks, & Probe (`bsd/dev/board/mali.c` or `rmx3511_gpu.c`):**
   - Exact sequence on Unisoc `ums9230` (`pmu_apb_regs` `0x64020000`, `gpu_apb_regs` `0x23000000`, `gpu_dvfs_apb_regs` `0x23014000`, `aon_apb_regs` `0x64000000`) to ungate power/clocks (cross-checked against `/vendor/lib/modules/mali_kbase.ko` or `sprd` clock/power drivers), clear `top-force-shutdown`, reset Mali, and read `GPU_ID` (`0x9091` / Valhall Mali-G57) + `L2_FEATURES` / `AS_PRESENT` / `JS_PRESENT`.
2. **Stage B — Mali MMU (`AS0`), Cache Coherency, & Job Manager Self-Test:**
   - Setting up Mali's built-in 4-level AArch64/LPAE page tables (`MEMATTR`, `TRANSCFG`, `TRANSTAB`), GPU IRQ/polling (`JOB`/`MMU`/`GPU` SPI 60), and executing a minimal kernel-space `WRITE_VALUE` / `RUN_JOB` / cache-flush test with a fence before touching userland.
3. **Stage C — `BoardGPU.cpp` UserClient / `drm_panfrost` UAPI Bridge:**
   - Extending `iokit/Kernel/BoardGPU.cpp` (or adding a Panfrost-shaped `HakiosGPU` selector set matching Linux `panfrost_drm.h`: `GET_PARAM`, `CREATE_BO`, `MMAP_BO`, `SUBMIT`, `WAIT_BO`, `MADVISE`, plus `IOSurface` backing import).
4. **Stage D — Userland Darwin `arm64` Mesa Panfrost + `eagl.c` / `libhakios-gl.dylib` Integration:**
   - Cross-compiling Mesa **Panfrost** (`gallium-drivers=panfrost`, `osmesa`, Valhall compiler) for iOS/Darwin `arm64` with a `darwin-drm` Panfrost shim talking to `HakiosGPU`, wiring `OES_EGL_image` -> `IOSurface` zero-copy or readback in `gl_osmesa.c` / `eagl.c`, and packaging `libOSMesa.8.dylib` + `libhakios-gl.dylib` cleanly (either fitting `boot_a` or loading from UFS) so `backboardd` (`EAGLContext`) renders via Mali-G57.
5. **Quick Wins Meanwhile (optional pre-step before full Mali):**
   - Whether Unisoc DPU (`0x31000000`) double-buffering / TE vsync (`fb_double=1` / `fb_scan`) or CPU `OSMesa`/`llvmpipe` can improve immediate UI smoothness while Mali stages A–D are built.
