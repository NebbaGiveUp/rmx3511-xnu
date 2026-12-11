# Realme C35 (RMX3511) — Bare-Metal XNU Port

## Hardware Profile (Stage 1 Verified)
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
- [ ] Stage 2: Plain `arm64` XNU kernel build + `ums9230` board package
- [ ] Stage 3: `uniLoader` EL2->EL1 handoff + Apple DeviceTree boot
