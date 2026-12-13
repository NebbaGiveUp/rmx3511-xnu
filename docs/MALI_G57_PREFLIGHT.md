# RMX3511 (Realme C35) Mali-G57 GPU Pre-Flight Results

Verified from the live device (`adb`), `/tmp/mali_kbase.ko`, `/home/nebbagiveup/Documents/xnu/nyx_android_kernel_realme_c35/drivers/clk/sprd/ums9230-clk.c`, `/home/nebbagiveup/Documents/xnu/live_c35.dts`, `/home/nebbagiveup/Documents/xnu/xnu-12377-hakios/iokit/Kernel/BoardGPU.cpp`, and `/home/nebbagiveup/Documents/xnu/hakios-xnu-kernel/userland/userland/src/eagl.c`.

## 1. `boot_a` Partition Headroom
- `blockdev --getsize64 /dev/block/by-name/boot_a` = `67108864` bytes (**64 MB**).
- Current `xnu_boot.img` is `23273472` bytes (~22.2 MB), leaving **~41.8 MB headroom** inside `boot_a` for an expanded `md0.apfs` with Mesa Panfrost (`no LLVM`).

## 2. Exact `ums9230` (`T616`) Power, Clock, and Syscon Sequence
From `/tmp/mali_kbase.ko` and `drivers/clk/sprd/ums9230-clk.c`:
- **PMU Power Domain (`pmu_apb_regs` = `0x64020000`):**
  - `top-force-shutdown = <0x0f 0x2c4 0x2000000>`.
  - In `mali_power_mode_change` (`0x43288..0x432c0`), power-on clears bit 25 (`0x2000000`) at `0x640202c4`, waits (`__const_udelay`), then calls `mali_clock_on()`.
- **AON APB Clock Gate (`aon_apb_regs` = `0x64000000`, `ums9230-clk.c:863-864`):**
  - `gpu_eb`: offset `0x0` (SET bank `+0x1000`), `BIT(11)` (`0x800`).
- **GPU APB Clocks (`gpu_apb_regs` = `0x23000000`, `ums9230-clk.c:1683-1710`):**
  - `0x23000004` (`gpu_core_gate` / `gpu_core_clk`): `BIT(0)` gate; bits `[6:4]` mux (`0`=26M, `1`=384M `twpll_384m`, `2`=512M `twpll_512m`, `3`=614.4M `lpll_614m4`, `4`=768M `twpll_768m`, `5`=GPLL); bits `[10:8]` div.
  - `0x23000008` (`gpu_mem_gate` / `gpu_mem_clk`): `BIT(0)` gate; bits `[6:4]` mux; bits `[10:8]` div.
  - `0x2300000c` (`gpu_sys_gate` / `gpu_sys_clk`): `BIT(0)` gate; bits `[6:4]` div.
- **DVFS / QoS (`mali_platform_init` `0x4167c..0x41824` & `mali_clock_on` `0x42d90..0x43140`):**
  - Checks `/hwfeature/auto/efuse` (`T616` on this device).
  - `topdvfs_controller` (`0x64014000`): offsets `0xe8` (`mask 0x1ff`) and `0x10` (`mask 0x1` / `0xffff`).
  - `gpu_dvfs_apb_regs` (`0x23014000`): offsets `0x8c` (`mask 0x7`), `0x20` (`mask 0x171`), `0xa4` (`mask 0x3`), and index table offsets `0x48, 0x4c, 0x50, 0x54, 0x58, 0x5c, 0x60, 0x64` (`0xc000` / `0x1c00` updates), plus `gpu_core0_state`, `cur_st_st0`, and `sprd,qos` updates.

## 3. DPU DT & Local Source (`live_c35.dts:1835-1915` + `nyx_android_kernel_realme_c35`)
- `dpu@31000000` (`sprd,qogirl6-dpu`): `reg = <0x31000000 0x1000>`, IRQ `0x1b` (`SPI 27`), `iommus = <0x28>` (`0x31000000`/`0x31000800`), connected to `dsi@31100000` (`sprd,qogirl6-dsi-host`).
- Full Unisoc DPU driver source exists locally under `nyx_android_kernel_realme_c35/drivers/gpu/drm/sprd/qogirl6/`.

## 4. `BoardGPU.cpp` & `eagl.c` Contract Audit
- `BoardGPU.cpp` (`HakiosGPUUserClient::externalMethod`, lines `2075–2244`) switches on `kMsmGetParam`, `kMsmSetParam`, `kMsmGemCpuFini`, `kMsmSubmitQueueClose`, `kMsmGemNew`, `kMsmGemInfo`, `kMsmGemCpuPrep`, `kMsmGemSubmit`, `kMsmWaitFence`, `kMsmGemMadvise`, `kMsmSubmitQueueNew`, `kMsmSubmitQueueQuery`, `kDrmGemClose`, `kHakiosGPUWorked`, `kHakiosSurface`, `kHakiosShow`, `kHakiosBootProgress`, `kHakiosHost`, `kHakiosUserMemory`, backed by `hakios_gpu_*` C hooks (lines `55–75`).
- `eagl.c` + `gl_osmesa.c` + `board/gl.h`: `eagl.c` hooks `EAGLContext` API 3 cleanly and only calls 5 backend helpers in `board/gl.h` (`hakios_gl_create`, `hakios_gl_make_current`, `hakios_gl_destroy`, `hakios_gl_library`, `hakios_gl_surface_texture`) plus standard `gl*` entrypoints generated via `mkeagl.py` (`eagl_gen.h`). Swapping `gl_osmesa.c` for a surfaceless EGL + Mesa Panfrost backend leaves `eagl.c` almost untouched.
