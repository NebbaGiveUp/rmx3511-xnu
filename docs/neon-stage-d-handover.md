# Realme C35 (RMX3511) Mali-G57 Panfrost — Stage D Handover for Neon

**Repo:** `https://github.com/NebbaGiveUp/rmx3511-xnu.git` (`main` at `40b5a65`)  
**Target SoC / GPU:** Unisoc T616 (`ums9230`), ARM Mali-G57 MP1 (`GPU_ID=0x90910010`, `r0p1`, Valhall JM v9)  
**OS:** `xnu-12377-hakios` (`iOS 16.5` / `20F66`), Stage 6 (`SpringBoard` + `backboardd`)

---

## 1. Current Hardware & Build State

- **Stages A, B, and C:** Verified passing on silicon (`67638fd`):
  - `rmx3511-gpu: cached probe=ok rst=1 GPU_ID=0x90910010 pmu=0x08000000 dvfs=0x00001003 L2=1 TILER=1 SHADER=1`
  - `rmx3511-gpu: cached L2=0x07110206 MMU=0x00002830 AS=0xff JS=0x7 TLS=0x0 AFBC=0x0 STK=0x1`
  - `rmx3511-gpu: cached THR=1024/512/512/00048000 JS0..2=0000020e/00001c9e/0000001e`
  - `rmx3511-gpu: cached stageB AS0=active SPI92=9 NULL=1(0x1) T1=1(0x0) T2=1(0x1) T3=0(0x10258) T4=1(0x1) MMU=0x0`
  - `mali_test PASS (26/26)` (includes `GET_PARAM`, `CREATE_BO`, `MMAP_BO`, chained `SYSTEM_TIMESTAMP` jobs, and zero-copy `kPanfrostImportIOSurface`).
  - Hardware alignment note from Stage B/C: `0x90910010` requires 128-byte (`0x80`) job descriptor alignment (`T3` at `+0x40` faulted `0x10258`). Mesa `v9.xml` already sets `align="128"` on Valhall job headers.

- **Stage D — Gate D1 (`gl_test` + Mesa 25.0.7 Panfrost):**
  - Cross-compiled Mesa `25.0.7` (no LLVM, `-Dplatforms= -Degl=enabled -Dgles1=disabled -Dgles2=enabled -Dopengl=false -Dglx=disabled -Dgbm=disabled -Dglvnd=disabled -Dgallium-drivers=panfrost -Dbuildtype=minsize -Dstrip=true`) targeting `arm64` (`iPhoneOS16.5.sdk`).
  - Output dylibs in `/home/nebbagiveup/Documents/xnu/xnu-12377-hakios-deps/build/mesa/out-panfrost/hakios/lib/`:
    - `libdrm.2.dylib` (`69K`)
    - `libEGL.1.dylib` (`564K`, symlink `libEGL.dylib`)
    - `libGLESv2.2.dylib` (`56K`, symlink `libGLESv2.dylib`)
    - `libgallium-25.0.7.dylib` (`12M`)
    - `bin/gl_test` (`53K`)
  - All `install_name`s and `LC_LOAD_DYLIB` entries are rewritten to `/hakios/lib/...` (zero `@rpath/`), stripped, and ad-hoc signed (`LC_CODE_SIGNATURE` verified).
  - `scripts/build-md0.sh` (`MD0_MODE=stage6`) packages these into `out/md0.apfs` (`6045696` bytes compressed APFS, `scripts/check_md0.py` `MAX_SIZE = 24 MiB`) and runs `/hakios/bin/gl_test` from `/hakios/etc/rc.jobs`.

---

## 2. Files Added / Modified in Stage D (`2ff6418..40b5a65`)

- `drm/include/xf86drm.h`, `drm/include/xf86drmMode.h`, `drm/hakios_drm.c`:
  - Userland libdrm bridge to `HakiosGPU` IOKit selectors `0x100..0x10b`.
  - Advertises platform device `/dev/dri/renderD128` (`"panfrost"` `1.2.0`).
  - Clamps `PANFROST_BO_HEAP` (Mesa requests 128 MB in `pan_device.c`) to `8 MiB` (`HAKIOS_MALI_BO_HEAP_CAP`) and returns aligned `req->size` so `heap.top` stays within mapped `AS0` bounds.
  - Translates `CLOCK_MONOTONIC` timeouts to `mach_continuous_time()` ns for `BoardGPU::panfrostMsUntil()`.
  - Implements `hakios_drm_bo_mmap()` / `hakios_drm_munmap()` via `IOConnectMapMemory` / `IOConnectUnmapMemory`.
  - Handles `drmSyncobjExportSyncFile` / `drmSyncobjImportSyncFile` imported syncobjs cleanly via `kPanfrostWaitBO`.
  - Issues `dsb sy` before `kPanfrostSubmit` and tracks `drm` submit counters (`hakios_drm_get_stats()`).
- `patches/mesa-25.0.7-panfrost-darwin.patch`:
  - Enables `with_dri` and `dep_libdrm` for Panfrost on `darwin` in `meson.build`.
  - Routes `/dev/dri/*` in `src/loader/loader.c` to `hakios_drm_open_node()`.
  - Routes BO map/unmap in `src/panfrost/lib/kmod/pan_kmod.h` and `src/gallium/drivers/panfrost/pan_bo.c` to `hakios_drm_bo_mmap()` / `hakios_drm_munmap()`.
  - Guards `build_id_find_nhdr_for_addr()` in `src/gallium/drivers/panfrost/pan_disk_cache.c` under `#if defined(ENABLE_SHADER_CACHE) && !defined(__APPLE__)`.
- `scripts/build-mesa-panfrost.sh`: Builds `libdrm.2.dylib`, configures/builds Mesa `25.0.7` using `.venv` (`meson 1.12.1`, `mako`, `pyyaml`, `packaging`), fixes install names, strips, codesigns, and builds `tests/gl_test.c`.
- `tests/gl_test.c`: Gate D1 headless test (`EGL_PLATFORM_SURFACELESS_MESA`, `EGL_SURFACE_TYPE = EGL_PBUFFER_BIT`, `256x256` RGBA FBO, `glClearColor(16/255, 32/255, 48/255, 1.0)`, VBO-backed shaded RGB triangle, `glFinish()`, `glReadPixels()`, reports via `kPanfrostTestReport` `0x10c`).
- Kernel updates (`xnu-12377-hakios`, mirrored in `patches/0006` and `patches/0007`):
  - `BoardGPU.cpp`: `panfrostCreateBO()` writes `request->size` back; `panfrostSubmit()` computes max `b->panfrostFence` across `bo_handles[]` + `in_syncs[]` and waits via `hakios_mali_wait_fence()` before submitting.
  - `rmx3511_gpu.c`: `hakios_mali_record_test()` logs `stats sub=js0/js1 done=js0/js1 fail=js0/js1 err=0xjs0/0xjs1 mmu=0x...` into `rmx_gpu_cache[5]`.

---

## 3. Exact Silicon Findings So Far & Current Pending Boot

1. **Boot `d6613dd` & `4aafdc2`:**
   - `dyld` loaded all Mesa/DRM dylibs and `gl_test` with zero errors.
   - `eglGetPlatformDisplayEXT(EGL_PLATFORM_SURFACELESS_MESA)` and `eglInitialize()` succeeded (`Mali-G57 (Panfrost)`).
   - `eglChooseConfig` initially returned `ncfg=0` until `EGL_SURFACE_TYPE, EGL_PBUFFER_BIT` was added.
   - `gl_test` then ran `glClear` + `glDrawArrays` + `glFinish()` + `glReadPixels()` and logged:
     `rmx3511-gpu: gl_test FAIL err=0x0 nonbg=0 bg=102030ff mid=102030 top=102030`
2. **Boot `5470d3a` (with kernel submit/done/fail stats):**
   - `rmx3511-gpu: stats sub=0/7 done=0/6 fail=0/1 err=0x0/0x58 mmu=0x0`
   - `Stage B` (`5` `JS1` submits, including intentional `T3` `0x58` fault) + `mali_test` (`2` `JS1` submits) = `7` total `JS1` submits.
   - **`gl_test` made `0` calls to `hakios_mali_submit()` (`JS0=0`, `JS1=0`)**, yet `glReadPixels()` returned `bg=102030ff` (`glClearColor`).
3. **Just Flashed & Rebooted (`40b5a65` — NOT YET INSPECTED IN `console-ramoops-0`):**
   - `xnu_boot.img` (`25174016` B, SHA-256 `ae29bad16f897cfe88de83f5d4e17f93833ea7130a9f3bf367a8d0025bbabb67`) was flashed to `/dev/block/by-name/boot_a` and the phone was rebooted into XNU.
   - `40b5a65` adds `drm=calls/ok/err(e<errno>)` from `hakios_drm_get_stats()` into `gl_test`'s `kPanfrostTestReport` line.

---

## 4. Immediate Next Step (First Action When Resuming)

1. Once the phone has booted XNU past `rc.jobs`, boot back into RisingOS, connect `adb`, and read `/sys/fs/pstore/console-ramoops-0`:
   ```bash
   adb shell "su -c 'grep -E \"rmx3511-gpu|gl_test|stats|recover\" /sys/fs/pstore/console-ramoops-0 | tail -n 30'"
   ```
2. **Interpret `drm=calls/ok/err(e<errno>)`:**
   - **If `calls > 0` and `err > 0`:** `BoardGPU::panfrostSubmit()` rejected `DRM_IOCTL_PANFROST_SUBMIT` before `hakios_mali_submit()` (check `errno` / `out_sync` / `in_syncs` / `bo_handles` validation in `BoardGPU::panfrostSubmit()`, and check why `st_ReadPixels` still saw `102030ff`).
   - **If `calls == 0`:** Mesa never called `DRM_IOCTL_PANFROST_SUBMIT` at all — check `src/gallium/drivers/panfrost/pan_job.c`, `pan_jm.c`, `pan_resource.c` (`panfrost_ptr_map`), or `gl_test.c` (`PAN_MESA_DEBUG=noafbc,trace,sync` / `stderr` redirect into `kPanfrostTestReport`) to see why `glClear` + `glDrawArrays` + `glFinish` bypassed `DRM_IOCTL_PANFROST_SUBMIT`.
3. Once Gate D1 logs `gl_test PASS` with `nonbg > 0` and `MMU=0x0`, move to **Gate D2** (`gl_panfrost.c` implementing the 5 `board/gl.h` hooks in `hakios-xnu-kernel/userland/userland/src/board/gl.h` for `eagl.c` / `backboardd`, first D2a FBO-to-IOSurface copy, then D2b zero-copy `hakios_drm_import_iosurface()`).
