# Realme C35 (RMX3511) Bare-Metal XNU Port

## Hardware Profile (Stage 1)
- **SoC:** Unisoc Tiger T616 (`ums9230`), 6x Cortex-A55 + 2x Cortex-A75 (ARMv8.2-A, plain `arm64`)
- **Boot EL:** `EL2` (`CurrentEL = 0x2`)
- **Arch Timer:** `26 MHz` (`CNTFRQ_EL0 = 0x018cba80`), Virtual PPI 11 / NS Phys PPI 14
- **Page Granule:** Native 16 KB supported (`ID_AA64MMFR0 = 0x00101122`, 40-bit PA)
- **GICv3:** `GICD = 0x10000000` (128 KiB), `GICR = 0x10040000` (1 MiB)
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
- [ ] Stage 5/6 (Task 7 Steps 4-5 & Task 8): iOS 16.5 (`iPhone10,3`) CLI root -> SpringBoard on UFS
- [x] Stage 6 (Task 9): Hardware input (`gpio-keys`/PMIC EIC buttons + Novatek NT36672C SPI3 touchscreen) *(implemented & built; pending phone test)* — verified on hardware (`power`/`vol+`/`vol-`, NT36672C `fw_ver=0xa7` `pid=0x5f79`, multitouch)
