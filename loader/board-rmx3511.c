/* SPDX-License-Identifier: GPL-2.0 */
#include <stdint.h>
#include <board.h>
#include <util.h>
#include <drivers/framework.h>
#include <lib/simplefb.h>
#include <lib/debug.h>

extern const uint8_t kernel[];
extern const uint8_t dtb[];
extern const uint8_t ramdisk[];
extern const uint8_t ramdisk_size[];

#define READ_SYSREG(reg) ({ uint64_t _v; __asm__ volatile("mrs %0, " #reg : "=r" (_v)); _v; })

#define KERNEL_VIRT_BASE   0xFFFFFFF004000000ULL
#define PHYS_BASE          0x100000000ULL
#define WIN_SIZE           0x7A000000ULL
#define PAGE_SIZE_MAX      0x4000ULL
#define DT_MAX_SIZE        0x10000ULL
#define PANIC_LOG_RESERVE  0x100000ULL
#define PANIC_LOG_SIZE     0x80000U
#define PANIC_LOG_BASE     (PHYS_BASE + WIN_SIZE - PANIC_LOG_RESERVE)
#define NVRAM_BANK_SIZE    0x2000U
#define BOOT_LINE_LENGTH   1024U

#define IO_BASE            0x10000000ULL
#define IO_SIZE            0x60000000ULL
#define GIC_DIST           0x10000000ULL
#define GIC_REDIST         0x10040000ULL
#define FB_BASE            0x9E000000ULL
#define FB_WIDTH           1080U
#define FB_HEIGHT          2408U
#define FB_STRIDE          (FB_WIDTH * 4U)

#define AON_APB_BASE       0x64000000ULL
#define AON_APB_EB0        (AON_APB_BASE + 0x0008ULL)
#define AON_APB_EB1        (AON_APB_BASE + 0x0018ULL)
#define AON_AP_WDG_EB      (1U << 29)
#define AON_AP_WDG_RTC_EB  (1U << 7)

#define AP_WDG_BASE        0x644E0000ULL

#define ADI_BASE           0x64200000ULL
#define ADI_SLAVE_PBASE    (ADI_BASE + 0x20000ULL)
#define ADI_RD_CMD         (ADI_BASE + 0x28ULL)
#define ADI_RD_DATA        (ADI_BASE + 0x2CULL)
#define ADI_ARM_FIFO_STS   (ADI_BASE + 0x30ULL)
#define ADI_RD_CMD_BUSY    (1U << 31)
#define ADI_FIFO_EMPTY     (1U << 10)
#define ADI_FIFO_FULL      (1U << 11)
#define ADI_POLL_LIMIT     100000U

#define PMIC_WDT_BASE      (ADI_SLAVE_PBASE + 0x0040ULL)
#define SC2730_MODULE_EN   (ADI_SLAVE_PBASE + 0x1808ULL)
#define SC2730_CLK_EN      (ADI_SLAVE_PBASE + 0x1810ULL)
#define SC2730_WDG_EN_BIT  (1U << 2)

#define WDG_CTRL           0x08ULL
#define WDG_INT_CLR        0x0CULL
#define WDG_INT_RAW        0x10ULL
#define WDG_CNT_LOW        0x18ULL
#define WDG_CNT_HIGH       0x1CULL
#define WDG_LOCK           0x20ULL
#define WDG_UNLOCK_KEY     0xE551U
#define WDG_INT_EN_BIT     (1U << 0)
#define WDG_CNT_EN_BIT     (1U << 1)
#define WDG_RST_EN_BIT     (1U << 3)

#define PSCI_AFFINITY_INFO 0xC4000004U
#define PSCI_AFFINITY_OFF  1LL
#define PSCI_NOT_SUPPORTED (-1LL)

#define UFS_BASE           0x20200000ULL
#define UFS_AP_APB_EN      0x2000000CULL
#define UFS_AP_AHB_CLK     0x20403124ULL
#define UFS_AON_APB_EN     0x64000004ULL

#define MH_MAGIC_64        0xFEEDFACFU
#define LC_UNIXTHREAD      0x5U
#define LC_SEGMENT_64      0x19U

struct boot_video {
uint64_t v_baseAddr, v_display, v_rowBytes, v_width, v_height, v_depth;
};

struct boot_args {
uint16_t revision;
uint16_t version;
uint64_t virtBase;
uint64_t physBase;
uint64_t memSize;
uint64_t topOfKernelData;
struct boot_video video;
uint32_t machineType;
uint64_t deviceTreeP;
uint32_t deviceTreeLength;
char commandLine[BOOT_LINE_LENGTH];
uint64_t bootFlags;
uint64_t memSizeActual;
};

struct mach_header_64 {
uint32_t magic, cputype, cpusubtype, filetype, ncmds, sizeofcmds, flags, reserved;
};

struct load_command {
uint32_t cmd, cmdsize;
};

struct segment_command_64 {
uint32_t cmd, cmdsize;
char segname[16];
uint64_t vmaddr, vmsize, fileoff, filesize;
uint32_t maxprot, initprot, nsects, flags;
};

struct dt_writer {
uint8_t *base, *cur, *end;
uint32_t *counts[16];
int depth;
int overflow;
};

/* Kept in .bss: protects 4 KB stack and eliminates NEON stack-init copies */
static struct dt_writer dt_w;
static uint8_t nvram_image[NVRAM_BANK_SIZE];
static uint8_t seed_buf[256];
static uint8_t dt_field_buf[64];
static uint32_t dt_spare[2];
static volatile uint32_t dt_dsize[2];
static volatile uint64_t dt_pram_reg[2];
static volatile uint64_t dt_ranges[3];
static volatile uint64_t dt_gic_reg[4];
static volatile uint64_t dt_ramdisk[2];
static uint32_t dt_ufs_probe[11];
static uint32_t crc32_tab[256];

static __attribute__((noinline)) void mmio_zero(void *dst, uint64_t n)
{
volatile uint8_t *p = (volatile uint8_t *)dst;
while (n--)
*p++ = 0;
}

static __attribute__((noinline)) void mmio_copy(void *dst, const void *src, uint64_t n)
{
volatile uint8_t *d = (volatile uint8_t *)dst;
const volatile uint8_t *s = (const volatile uint8_t *)src;
while (n--)
*d++ = *s++;
}

static __attribute__((noinline)) void aligned_zero(void *dst, uint64_t n)
{
volatile uint8_t *p = (volatile uint8_t *)dst;
if (((uintptr_t)p & 7U) == 0) {
volatile uint64_t *q = (volatile uint64_t *)p;
while (n >= 8) {
*q++ = 0;
n -= 8;
}
p = (volatile uint8_t *)q;
}
while (n--)
*p++ = 0;
}

static __attribute__((noinline)) void aligned_copy(void *dst, const void *src, uint64_t n)
{
volatile uint8_t *d = (volatile uint8_t *)dst;
const volatile uint8_t *s = (const volatile uint8_t *)src;
if ((((uintptr_t)d | (uintptr_t)s) & 7U) == 0) {
volatile uint64_t *dq = (volatile uint64_t *)d;
const volatile uint64_t *sq = (const volatile uint64_t *)s;
while (n >= 8) {
*dq++ = *sq++;
n -= 8;
}
d = (volatile uint8_t *)dq;
s = (const volatile uint8_t *)sq;
}
while (n--)
*d++ = *s++;
}

static uint32_t xnu_strlen(const char *s)
{
uint32_t n = 0;
while (s[n])
n++;
return n;
}

static void hex64(uint64_t val, char out[19])
{
static const char hex[] = "0123456789abcdef";
out[0] = hex[0];
out[1] = 0x78;
for (int i = 0; i < 16; i++)
out[2 + i] = hex[(val >> (60 - i * 4)) & 0xf];
out[18] = 0;
}

static void print_hex(const char *label, uint64_t val)
{
char buf[19];
hex64(val, buf);
printk(KERN_INFO, "[xnu] %s = %s\n", label, buf);
}

static int64_t psci_affinity_info(uint64_t target_mpidr)
{
	register uint64_t x0 __asm__("x0") = PSCI_AFFINITY_INFO;
	register uint64_t x1 __asm__("x1") = target_mpidr;
	register uint64_t x2 __asm__("x2") = 0;
	register uint64_t x3 __asm__("x3") = 0;

	__asm__ volatile("smc #0"
		: "+r" (x0), "+r" (x1), "+r" (x2), "+r" (x3)
		:: "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11",
		   "x12", "x13", "x14", "x15", "x16", "x17", "memory");
	return (int64_t)x0;
}

static inline uint32_t mmio_read32(uint64_t addr)
{
	uint32_t v = *(volatile uint32_t *)(uintptr_t)addr;
	__asm__ volatile("dsb sy" ::: "memory");
	return v;
}

static inline void mmio_write32(uint64_t addr, uint32_t val)
{
	*(volatile uint32_t *)(uintptr_t)addr = val;
	__asm__ volatile("dsb sy" ::: "memory");
}

static int adi_wait_fifo_empty(void)
{
	for (uint32_t i = 0; i < ADI_POLL_LIMIT; i++) {
		if (mmio_read32(ADI_ARM_FIFO_STS) & ADI_FIFO_EMPTY)
			return 0;
	}
	return -1;
}

static int adi_read16(uint64_t reg_paddr, uint16_t *out)
{
	if (adi_wait_fifo_empty() != 0)
		return -1;

	mmio_write32(ADI_RD_CMD, (uint32_t)reg_paddr);

	uint32_t v = 0;
	int busy = 1;
	for (uint32_t i = 0; i < ADI_POLL_LIMIT; i++) {
		v = mmio_read32(ADI_RD_DATA);
		if (!(v & ADI_RD_CMD_BUSY)) {
			busy = 0;
			break;
		}
	}
	if (busy)
		return -2;

	uint32_t got_addr = (v >> 16) & 0x7FFFU;
	uint32_t exp_addr = (uint32_t)((reg_paddr & 0x1FFFFULL) >> 2);
	if (got_addr != exp_addr) {
		print_hex("adi_rd_mism  ", v);
		return -3;
	}

	*out = (uint16_t)(v & 0xFFFFU);
	return 0;
}

static int adi_write16(uint64_t reg_paddr, uint16_t val)
{
	if (adi_wait_fifo_empty() != 0)
		return -1;

	int full = 1;
	for (uint32_t i = 0; i < ADI_POLL_LIMIT; i++) {
		if (!(mmio_read32(ADI_ARM_FIFO_STS) & ADI_FIFO_FULL)) {
			full = 0;
			break;
		}
	}
	if (full)
		return -2;

	mmio_write32(reg_paddr, (uint32_t)val);

	if (adi_wait_fifo_empty() != 0)
		return -3;

	return 0;
}

static void stop_watchdogs(void)
{
	uint16_t mod_en = 0, clk_en = 0;
	int rc = adi_read16(SC2730_MODULE_EN, &mod_en);
	if (rc != 0) {
		print_hex("pmic_mod_err ", (uint64_t)(int64_t)rc);
	} else {
		print_hex("pmic_mod_en  ", mod_en);
		if (adi_read16(SC2730_CLK_EN, &clk_en) == 0)
			print_hex("pmic_clk_en  ", clk_en);

		if (mod_en & SC2730_WDG_EN_BIT) {
			uint16_t ctrl = 0, raw = 0, cnt_lo = 0, cnt_hi = 0;
			(void)adi_read16(PMIC_WDT_BASE + WDG_CTRL, &ctrl);
			(void)adi_read16(PMIC_WDT_BASE + WDG_INT_RAW, &raw);
			(void)adi_read16(PMIC_WDT_BASE + WDG_CNT_LOW, &cnt_lo);
			(void)adi_read16(PMIC_WDT_BASE + WDG_CNT_HIGH, &cnt_hi);
			print_hex("pmic_wdg_pre ", ((uint64_t)ctrl << 32) | ((uint64_t)cnt_hi << 16) | cnt_lo);
			print_hex("pmic_wdg_raw ", raw);

			uint16_t new_ctrl = (uint16_t)(ctrl & ~(WDG_INT_EN_BIT | WDG_CNT_EN_BIT | WDG_RST_EN_BIT));
			(void)adi_write16(PMIC_WDT_BASE + WDG_LOCK, WDG_UNLOCK_KEY);
			(void)adi_write16(PMIC_WDT_BASE + WDG_CTRL, new_ctrl);
			(void)adi_write16(PMIC_WDT_BASE + WDG_INT_CLR, (uint16_t)(WDG_INT_EN_BIT | WDG_RST_EN_BIT));
			(void)adi_write16(PMIC_WDT_BASE + WDG_LOCK, 0U);

			uint16_t post_ctrl = 0, post_lo = 0;
			(void)adi_read16(PMIC_WDT_BASE + WDG_CTRL, &post_ctrl);
			(void)adi_read16(PMIC_WDT_BASE + WDG_CNT_LOW, &post_lo);
			print_hex("pmic_wdg_post", ((uint64_t)post_ctrl << 16) | post_lo);
		}
	}

	uint32_t eb0 = mmio_read32(AON_APB_EB0);
	uint32_t eb1 = mmio_read32(AON_APB_EB1);
	print_hex("aon_eb0      ", eb0);
	print_hex("aon_eb1      ", eb1);

	if (eb0 & AON_AP_WDG_EB) {
		uint32_t ctrl = mmio_read32(AP_WDG_BASE + WDG_CTRL);
		uint32_t cnt_lo = mmio_read32(AP_WDG_BASE + WDG_CNT_LOW);
		print_hex("ap_wdg_pre   ", ((uint64_t)ctrl << 32) | cnt_lo);

		mmio_write32(AP_WDG_BASE + WDG_LOCK, WDG_UNLOCK_KEY);
		mmio_write32(AP_WDG_BASE + WDG_CTRL, ctrl & ~(WDG_INT_EN_BIT | WDG_CNT_EN_BIT | WDG_RST_EN_BIT));
		mmio_write32(AP_WDG_BASE + WDG_INT_CLR, WDG_INT_EN_BIT | WDG_RST_EN_BIT);
		mmio_write32(AP_WDG_BASE + WDG_LOCK, 0U);

		uint32_t post_ctrl = mmio_read32(AP_WDG_BASE + WDG_CTRL);
		print_hex("ap_wdg_post  ", post_ctrl);
	}
}

static void fill_bar(uint32_t argb, uint32_t rows)
{
volatile uint32_t *fb = (volatile uint32_t *)(uintptr_t)FB_BASE;
for (uint32_t i = 0; i < FB_WIDTH * rows; i++)
fb[i] = argb;
__asm__ volatile("dsb sy" ::: "memory");
}

static void fill_banner(uint32_t argb)
{
fill_bar(argb, 120U);
}

static void draw_rgb_check(void)
{
	volatile uint32_t *fb = (volatile uint32_t *)(uintptr_t)FB_BASE;
	for (uint32_t y = 64U; y < 96U; y++) {
		volatile uint32_t *row = fb + y * FB_WIDTH;
		for (uint32_t x = 0; x < FB_WIDTH; x++) {
			if (x < FB_WIDTH / 3U)
				row[x] = 0x00FF0000U;
			else if (x < (FB_WIDTH * 2U) / 3U)
				row[x] = 0x0000FF00U;
			else
				row[x] = 0x000000FFU;
		}
	}
	__asm__ volatile("dsb sy" ::: "memory");
}

static void probe_ufs_ro(void)
{
	uint32_t aon_ufs = mmio_read32(UFS_AON_APB_EN);
	uint32_t apb_ufs = mmio_read32(UFS_AP_APB_EN);
	uint32_t ahb_ufs = mmio_read32(UFS_AP_AHB_CLK);

	dt_ufs_probe[0] = aon_ufs;
	dt_ufs_probe[1] = apb_ufs;
	dt_ufs_probe[2] = ahb_ufs;

	print_hex("ufs_aon_en   ", aon_ufs);
	print_hex("ufs_apb_en   ", apb_ufs);
	print_hex("ufs_ahb_clk  ", ahb_ufs);

	if ((apb_ufs & 1U) && (aon_ufs & 0x1800U)) {
		dt_ufs_probe[3] = mmio_read32(UFS_BASE + 0x00ULL);
		dt_ufs_probe[4] = mmio_read32(UFS_BASE + 0x08ULL);
		dt_ufs_probe[5] = mmio_read32(UFS_BASE + 0x30ULL);
		dt_ufs_probe[6] = mmio_read32(UFS_BASE + 0x34ULL);
		dt_ufs_probe[7] = mmio_read32(UFS_BASE + 0x60ULL);
		dt_ufs_probe[8] = mmio_read32(UFS_BASE + 0x58ULL);
		dt_ufs_probe[9] = mmio_read32(UFS_BASE + 0x50ULL);
		dt_ufs_probe[10] = mmio_read32(UFS_BASE + 0x54ULL);
		print_hex("ufs_cap      ", dt_ufs_probe[3]);
		print_hex("ufs_ver      ", dt_ufs_probe[4]);
		print_hex("ufs_hcs      ", dt_ufs_probe[5]);
		print_hex("ufs_hce      ", dt_ufs_probe[6]);
		print_hex("ufs_utrlrsr  ", dt_ufs_probe[7]);
	} else {
		for (unsigned i = 3U; i < 11U; i++)
			dt_ufs_probe[i] = 0U;
	}
}

static void delay_sec(uint64_t sec)
{
uint64_t freq = READ_SYSREG(cntfrq_el0);
if (freq == 0)
freq = 26000000ULL;
uint64_t end = READ_SYSREG(cntvct_el0) + freq * sec;
while (READ_SYSREG(cntvct_el0) < end)
__asm__ volatile("yield");
}

static int dt_room(struct dt_writer *w, uint64_t n)
{
if (!w->overflow && w->end != 0 && (uint64_t)(w->end - w->cur) < n)
w->overflow = 1;
return !w->overflow;
}

static void dt_prop(struct dt_writer *w, const char *name, const void *data, uint32_t len)
{
uint32_t pad = (len + 3U) & ~3U;
if (!dt_room(w, 36ULL + pad))
return;
mmio_zero(w->cur, 32);
mmio_copy(w->cur, name, xnu_strlen(name));
mmio_copy(w->cur + 32, &len, 4);
mmio_zero(w->cur + 36, pad);
if (len > 0)
mmio_copy(w->cur + 36, data, len);
w->cur += 36U + pad;
((volatile uint32_t *)w->counts[w->depth - 1])[0]++;
}

static void dt_prop_str(struct dt_writer *w, const char *name, const char *value)
{
dt_prop(w, name, value, xnu_strlen(value) + 1U);
}

static void dt_prop_u32(struct dt_writer *w, const char *name, uint32_t value)
{
dt_prop(w, name, &value, sizeof(value));
}

static void dt_prop_u64(struct dt_writer *w, const char *name, uint64_t value)
{
dt_prop(w, name, &value, sizeof(value));
}

static void dt_prop_padded(struct dt_writer *w, const char *name, const char *value, uint32_t size)
{
mmio_zero(dt_field_buf, sizeof(dt_field_buf));
mmio_copy(dt_field_buf, value, xnu_strlen(value));
dt_prop(w, name, dt_field_buf, size);
}

static void dt_begin(struct dt_writer *w, const char *name)
{
if (w->depth > 0)
((volatile uint32_t *)w->counts[w->depth - 1])[1]++;
if (!dt_room(w, 8)) {
w->counts[w->depth++] = dt_spare;
return;
}
w->counts[w->depth++] = (uint32_t *)w->cur;
mmio_zero(w->cur, 8);
w->cur += 8;
dt_prop_str(w, "name", name);
}

static void dt_end(struct dt_writer *w)
{
w->depth--;
}

static void dt_add_cpu_node(uint32_t cpu_id, uint32_t core_idx, uint64_t reg_mpidr,
    uint64_t cntfrq, int is_boot)
{
	char name[5];
	name[0] = 'c';
	name[1] = 'p';
	name[2] = 'u';
	name[3] = (char)('0' + cpu_id);
	name[4] = '\0';

	dt_begin(&dt_w, name);
	dt_prop_str(&dt_w, "device_type", "cpu");
	dt_prop_str(&dt_w, "state", is_boot ? "running" : "waiting");
	dt_prop_u32(&dt_w, "reg", (uint32_t)reg_mpidr);
	dt_prop_u32(&dt_w, "cpu-id", cpu_id);
	dt_prop_u64(&dt_w, "timebase-frequency", cntfrq);
	dt_prop_u64(&dt_w, "fixed-frequency", cntfrq);
	dt_prop_u64(&dt_w, "clock-frequency", core_idx >= 6U ? 2000000000ULL : 1800000000ULL);
	dt_prop_u64(&dt_w, "bus-frequency", 100000000ULL);
	dt_prop_u64(&dt_w, "memory-frequency", 100000000ULL);
	dt_prop_u64(&dt_w, "peripheral-frequency", 24000000ULL);
	if (core_idx < 6U) {
		dt_prop_u32(&dt_w, "small-core", 1);
		dt_prop_u32(&dt_w, "cluster-type", 0x45U);
		dt_prop_u32(&dt_w, "die-cluster-id", 0U);
		dt_prop_u32(&dt_w, "cluster-core-id", core_idx);
	} else {
		dt_prop_u32(&dt_w, "cluster-type", 0x50U);
		dt_prop_u32(&dt_w, "die-cluster-id", 1U);
		dt_prop_u32(&dt_w, "cluster-core-id", core_idx - 6U);
	}
	dt_end(&dt_w);
}

static void nvram_chrp_header(uint8_t *h, uint8_t sig, uint32_t bytes, const char *name)
{
uint16_t blocks = (uint16_t)(bytes / 16U);
uint16_t sum;
mmio_zero(h, 16);
h[0] = sig;
h[2] = (uint8_t)blocks;
h[3] = (uint8_t)(blocks >> 8);
mmio_copy(h + 4, name, xnu_strlen(name));
sum = h[0];
for (int i = 2; i < 16; i++)
sum += h[i];
while (sum > 0xffU)
sum = (sum & 0xffU) + (sum >> 8);
h[1] = (uint8_t)sum;
}

static void build_nvram_image(uint8_t *image)
{
uint32_t lo = 1, hi = 0, generation = 1;
mmio_zero(image, NVRAM_BANK_SIZE);
nvram_chrp_header(image, 0x5a, 0x20, "nvram");
nvram_chrp_header(image + 0x20, 0x70, NVRAM_BANK_SIZE - 0x20, "common");
mmio_copy(image + 20, &generation, 4);
for (uint32_t i = 20; i < NVRAM_BANK_SIZE; i++) {
lo = (lo + image[i]) % 65521U;
hi = (hi + lo) % 65521U;
}
uint32_t adler = (hi << 16) | lo;
mmio_copy(image + 16, &adler, 4);
}

static void dcache_clean_poc(uint64_t pa, uint64_t len)
{
uint64_t ctr = READ_SYSREG(ctr_el0);
uint64_t dmin = (ctr >> 16) & 0xfULL;
uint64_t line = 4ULL << dmin;
if (line < 16ULL)
line = 64ULL;
uint64_t p = pa & ~(line - 1ULL);
uint64_t end = pa + len;
for (; p < end; p += line)
__asm__ volatile("dc civac, %0" :: "r" (p) : "memory");
__asm__ volatile("dsb sy\nisb" ::: "memory");
}

static uint32_t crc32_buf(const void *p, uint64_t len)
{
const volatile uint8_t *buf = (const volatile uint8_t *)p;
for (uint32_t i = 0; i < 256U; i++) {
uint32_t c = i;
for (int k = 0; k < 8; k++)
c = (c & 1U) ? (0xEDB88320U ^ (c >> 1)) : (c >> 1);
crc32_tab[i] = c;
}
uint32_t crc = 0xFFFFFFFFU;
for (uint64_t i = 0; i < len; i++)
crc = crc32_tab[(crc ^ buf[i]) & 0xFFU] ^ (crc >> 8);
return crc ^ 0xFFFFFFFFU;
}

static uint64_t place_ramdisk(uint64_t kern_hi, uint64_t *out_size)
{
uint64_t rd_raw = (uint64_t)(uintptr_t)ramdisk_size;
uint64_t rd_pa = (kern_hi + PAGE_SIZE_MAX - 1ULL) & ~(PAGE_SIZE_MAX - 1ULL);
uint64_t rd_size = (rd_raw + PAGE_SIZE_MAX - 1ULL) & ~(PAGE_SIZE_MAX - 1ULL);

if (rd_raw == 0) {
printk(KERN_ERR, "[xnu] empty embedded ramdisk! halting.\n");
fill_banner(0xffff0000U);
for (;;) __asm__ volatile("wfe");
}

aligned_zero((void *)(uintptr_t)rd_pa, rd_size);
aligned_copy((void *)(uintptr_t)rd_pa, ramdisk, rd_raw);

uint32_t got_crc = crc32_buf((const void *)(uintptr_t)rd_pa, rd_raw);
print_hex("rd_pa        ", rd_pa);
print_hex("rd_size      ", rd_size);
print_hex("rd_crc32     ", got_crc);

#ifdef MD0_CRC32
if (got_crc != (uint32_t)MD0_CRC32) {
print_hex("expected_crc ", (uint32_t)MD0_CRC32);
printk(KERN_ERR, "[xnu] md0 CRC32 mismatch! halting.\n");
fill_banner(0xffff0000U);
for (;;) __asm__ volatile("wfe");
}
#endif
fill_bar(0xff00ff00U, 64U);
draw_rgb_check();
*out_size = rd_size;
return rd_pa;
}

__asm__(
".text\n"
".balign 4096\n"
"rmx3511_secondary_trampoline:\n"
"	msr daifset, #0xf\n"
"	mrs x2, CurrentEL\n"
"	lsr x2, x2, #2\n"
"	cmp x2, #2\n"
"	b.ne 2f\n"
"	mov x3, #(1 << 31)\n"
"	msr hcr_el2, x3\n"
"	mov x3, #3\n"
"	msr cnthctl_el2, x3\n"
"	msr cntvoff_el2, xzr\n"
"	mov x3, #0x33ff\n"
"	msr cptr_el2, x3\n"
"	msr hstr_el2, xzr\n"
"	mrs x3, mpidr_el1\n"
"	msr vmpidr_el2, x3\n"
"	mrs x3, midr_el1\n"
"	msr vpidr_el2, x3\n"
"	mrs x3, id_aa64pfr0_el1\n"
"	ubfx x3, x3, #24, #4\n"
"	cbz x3, 1f\n"
"	mrs x3, s3_4_c12_c9_5\n"
"	orr x3, x3, #0xf\n"
"	msr s3_4_c12_c9_5, x3\n"
"	isb\n"
"	msr s3_4_c12_c11_0, xzr\n"
"1:\n"
"	mov x3, #0x0800\n"
"	movk x3, #0x30d0, lsl #16\n"
"	msr sctlr_el1, x3\n"
"	mov x3, #(3 << 20)\n"
"	msr cpacr_el1, x3\n"
"	mov x3, #0x3c5\n"
"	msr spsr_el2, x3\n"
"	msr elr_el2, x0\n"
"	ic iallu\n"
"	dsb sy\n"
"	isb\n"
"	eret\n"
"2:\n"
"	mrs x3, sctlr_el1\n"
"	bic x3, x3, #0x1\n"
"	bic x3, x3, #0x4\n"
"	bic x3, x3, #0x1000\n"
"	msr sctlr_el1, x3\n"
"	ic iallu\n"
"	dsb sy\n"
"	isb\n"
"	br x0\n"
);
extern void rmx3511_secondary_trampoline(void);

__attribute__((noreturn)) static void drop_el2_and_jump(uint64_t entry_pa, uint64_t ba_pa)
{
__asm__ volatile(
"msr daifset, #0xf\n"
"mrs x2, CurrentEL\n"
"lsr x2, x2, #2\n"
"cmp x2, #2\n"
"b.ne 2f\n"
"mov x3, #(1 << 31)\n"
"msr hcr_el2, x3\n"
"mov x3, #3\n"
"msr cnthctl_el2, x3\n"
"msr cntvoff_el2, xzr\n"
"mov x3, #0x33ff\n"
"msr cptr_el2, x3\n"
"msr hstr_el2, xzr\n"
"mrs x3, mpidr_el1\n"
"msr vmpidr_el2, x3\n"
"mrs x3, midr_el1\n"
"msr vpidr_el2, x3\n"
"mrs x3, id_aa64pfr0_el1\n"
"ubfx x3, x3, #24, #4\n"
"cbz x3, 1f\n"
"mrs x3, s3_4_c12_c9_5\n"
"orr x3, x3, #0xf\n"
"msr s3_4_c12_c9_5, x3\n"
"isb\n"
"msr s3_4_c12_c11_0, xzr\n"
"1:\n"
"ldr x3, =0x30d00800\n"
"msr sctlr_el1, x3\n"
"mov x3, #(3 << 20)\n"
"msr cpacr_el1, x3\n"
"mov x3, #0x3c5\n"
"msr spsr_el2, x3\n"
"msr elr_el2, %0\n"
"ic iallu\n"
"dsb sy\n"
"isb\n"
"mov x0, %1\n"
"mov x1, xzr\n"
"mov x2, xzr\n"
"mov x3, xzr\n"
"eret\n"
"2:\n"
"mrs x3, sctlr_el1\n"
"bic x3, x3, #0x1\n"
"bic x3, x3, #0x4\n"
"bic x3, x3, #0x1000\n"
"msr sctlr_el1, x3\n"
"ic iallu\n"
"dsb sy\n"
"isb\n"
"mov x0, %1\n"
"br %0\n"
:: "r" (entry_pa), "r" (ba_pa) : "x0", "x1", "x2", "x3", "memory"
);
__builtin_unreachable();
}

static int rmx3511_late_init(void)
{
fill_banner(0xff00ffffU);
printk(KERN_INFO, "\n\n=== RMX3511 XNU STAGE 3 LOADER ===\n");
stop_watchdogs();
probe_ufs_ro();

uint64_t ksize = (uint64_t)(dtb - kernel);
const struct mach_header_64 *mh = (const struct mach_header_64 *)kernel;
print_hex("embedded_pa  ", (uint64_t)(uintptr_t)kernel);
print_hex("embedded_sz  ", ksize);
print_hex("macho_magic  ", mh->magic);

if (mh->magic != MH_MAGIC_64) {
printk(KERN_ERR, "[xnu] bad Mach-O magic! halting.\n");
for (;;) __asm__ volatile("wfe");
}

uint64_t vm_lo = ~0ULL, vm_hi = 0, entry_va = 0;
const struct load_command *lc = (const struct load_command *)(mh + 1);
for (uint32_t i = 0; i < mh->ncmds; i++, lc = (const struct load_command *)((const uint8_t *)lc + lc->cmdsize)) {
if (lc->cmd == LC_SEGMENT_64) {
const struct segment_command_64 *sg = (const struct segment_command_64 *)lc;
if (sg->vmsize == 0)
continue;
if (sg->vmaddr < vm_lo)
vm_lo = sg->vmaddr;
if (sg->vmaddr + sg->vmsize > vm_hi)
vm_hi = sg->vmaddr + sg->vmsize;
} else if (lc->cmd == LC_UNIXTHREAD) {
const uint64_t *regs = (const uint64_t *)((const uint8_t *)lc + 16);
entry_va = regs[32];
}
}

print_hex("vm_lo        ", vm_lo);
print_hex("vm_hi        ", vm_hi);
print_hex("entry_va     ", entry_va);

if (vm_lo >= vm_hi || vm_lo < KERNEL_VIRT_BASE || entry_va == 0) {
printk(KERN_ERR, "[xnu] invalid Mach-O layout! halting.\n");
for (;;) __asm__ volatile("wfe");
}

uint64_t slide = PHYS_BASE - KERNEL_VIRT_BASE;
uint64_t kern_lo = vm_lo + slide;
uint64_t kern_hi = (vm_hi + slide + PAGE_SIZE_MAX - 1ULL) & ~(PAGE_SIZE_MAX - 1ULL);
uint64_t entry_pa = entry_va + slide;

printk(KERN_INFO, "[xnu] loading segments to physBase 0x100000000...\n");
lc = (const struct load_command *)(mh + 1);
for (uint32_t i = 0; i < mh->ncmds; i++, lc = (const struct load_command *)((const uint8_t *)lc + lc->cmdsize)) {
if (lc->cmd != LC_SEGMENT_64)
continue;
const struct segment_command_64 *sg = (const struct segment_command_64 *)lc;
if (sg->vmsize == 0)
continue;
uint8_t *dst = (uint8_t *)(uintptr_t)(sg->vmaddr + slide);
aligned_zero(dst, sg->vmsize);
if (sg->filesize > 0)
aligned_copy(dst, kernel + sg->fileoff, sg->filesize);
}

uint64_t rd_size = 0;
uint64_t rd_pa = place_ramdisk(kern_hi, &rd_size);
uint64_t dt_pa = rd_pa + rd_size;
uint64_t ba_pa = dt_pa + DT_MAX_SIZE;
uint64_t top = ba_pa + PAGE_SIZE_MAX;

if (top >= PANIC_LOG_BASE) {
printk(KERN_ERR, "[xnu] kernel + ramdisk exceeds RAM window! halting.\n");
fill_banner(0xffff0000U);
for (;;) __asm__ volatile("wfe");
}

aligned_zero((void *)(uintptr_t)PANIC_LOG_BASE, PANIC_LOG_SIZE);

printk(KERN_INFO, "[xnu] building Apple DeviceTree (rmx3511 / ums9230)...\n");
mmio_zero(&dt_w, sizeof(dt_w));
dt_w.base = (uint8_t *)(uintptr_t)dt_pa;
dt_w.cur  = (uint8_t *)(uintptr_t)dt_pa;
dt_w.end  = (uint8_t *)(uintptr_t)(dt_pa + DT_MAX_SIZE);

uint64_t cntfrq = READ_SYSREG(cntfrq_el0);
uint64_t mpidr = READ_SYSREG(mpidr_el1) & 0xFFFFFFULL;

uint64_t st = READ_SYSREG(cntvct_el0) ^ 0x9e3779b97f4a7c15ULL;
for (unsigned i = 0; i < sizeof(seed_buf); i++) {
st ^= st >> 12;
st ^= st << 25;
st ^= st >> 27;
seed_buf[i] = (uint8_t)((st * 0x2545F4914F6CDD1DULL) >> 56);
}
printk(KERN_INFO, "[dt1] seed ready\n");

static const char root_compat[] = "iPhone10,3\0AppleARM";
static const uint8_t zero16[16] = { 0 };
static const uint8_t fake_hash[48] = { 0x42 };
static const uint8_t fake_mac[6] = { 0x02, 0x35, 0x11, 0x00, 0x00, 0x01 };
static const uint8_t fake_bt[6] = { 0x02, 0x35, 0x11, 0x00, 0x00, 0x02 };

dt_begin(&dt_w, "device-tree");
dt_prop(&dt_w, "compatible", root_compat, sizeof(root_compat));
dt_prop_str(&dt_w, "model", "iPhone10,3");
dt_prop_str(&dt_w, "platform-name", "ums9230");
dt_prop_padded(&dt_w, "serial-number", "RMX3511XNU01", 32);
dt_prop_padded(&dt_w, "mlb-serial-number", "RMX3511MLB000001", 32);
dt_prop_padded(&dt_w, "model-number", "RMX3511", 32);
dt_prop_padded(&dt_w, "region-info", "LL/A", 32);
dt_prop_padded(&dt_w, "regulatory-model-number", "RMX3511", 32);
dt_prop_u32(&dt_w, "#address-cells", 2);
dt_prop_u32(&dt_w, "#size-cells", 2);

dt_begin(&dt_w, "chosen");
dt_prop(&dt_w, "random-seed", seed_buf, sizeof(seed_buf));
dt_prop_u64(&dt_w, "dram-base", PHYS_BASE);
dt_prop_u64(&dt_w, "dram-size", WIN_SIZE);
dt_prop_u32(&dt_w, "debug-enabled", 1);
dt_prop_u32(&dt_w, "ephemeral-storage", 1);
dt_prop_u32(&dt_w, "display-scale", 3);
dt_dsize[0] = FB_WIDTH;
dt_dsize[1] = FB_HEIGHT;
dt_prop(&dt_w, "display-size", (const void *)(uintptr_t)dt_dsize, sizeof(dt_dsize));
dt_prop_u32(&dt_w, "display-rotation", 0);
dt_prop_str(&dt_w, "psci-method", "smc");
dt_prop_u64(&dt_w, "hakios,secondary-entry", (uint64_t)(uintptr_t)rmx3511_secondary_trampoline);
dt_prop_str(&dt_w, "darwin-board", "rmx3511");
dt_prop_u64(&dt_w, "unique-chip-id", 0x0000351192300001ULL);
dt_prop_u32(&dt_w, "chip-id", 0x8015);
dt_prop_u32(&dt_w, "board-id", 0x06);
dt_prop(&dt_w, "mac-address-wifi0", fake_mac, sizeof(fake_mac));
dt_prop(&dt_w, "mac-address-bluetooth0", fake_bt, sizeof(fake_bt));
dt_prop(&dt_w, "boot-manifest-hash", fake_hash, sizeof(fake_hash));
dt_prop(&dt_w, "software-behavior", zero16, sizeof(zero16));
dt_prop_str(&dt_w, "firmware-version", "iBoot-8422.100.650");
dt_prop_u32(&dt_w, "certificate-production-status", 1);
dt_prop_u32(&dt_w, "certificate-security-mode", 1);
dt_prop_u32(&dt_w, "effective-production-status-ap", 1);
dt_prop_u32(&dt_w, "effective-security-mode-ap", 1);
dt_prop_u32(&dt_w, "secure-boot", 1);
dt_prop_str(&dt_w, "crypto-hash-method", "sha2-384");
dt_prop_u32(&dt_w, "security-domain", 1);
dt_prop_u32(&dt_w, "production-cert", 1);
dt_prop_u32(&dt_w, "development-cert", 0);
dt_prop_u32(&dt_w, "embedded-panic-log-size", PANIC_LOG_SIZE);
build_nvram_image(nvram_image);
dt_prop_u32(&dt_w, "nvram-bank-size", NVRAM_BANK_SIZE);
dt_prop_u32(&dt_w, "nvram-bank-count", 1);
dt_prop_u32(&dt_w, "nvram-current-bank", 0);
dt_prop(&dt_w, "nvram-proxy-data", nvram_image, sizeof(nvram_image));
dt_prop(&dt_w, "rmx3511,ufs-probe", dt_ufs_probe, sizeof(dt_ufs_probe));
dt_begin(&dt_w, "manifest-properties");
dt_end(&dt_w);
dt_begin(&dt_w, "memory-map");
dt_ramdisk[0] = rd_pa;
dt_ramdisk[1] = rd_size;
dt_prop(&dt_w, "RAMDisk", (const void *)(uintptr_t)dt_ramdisk, sizeof(dt_ramdisk));
dt_end(&dt_w);
dt_end(&dt_w);
printk(KERN_INFO, "[dt2] chosen+nvram done\n");

dt_begin(&dt_w, "defaults");
dt_prop_u32(&dt_w, "kern.vm_compressor", 2);
dt_end(&dt_w);

dt_begin(&dt_w, "product");
dt_prop_str(&dt_w, "product-name", "iPhone10,3");
dt_prop_str(&dt_w, "artwork-display-gamut", "sRGB");
dt_begin(&dt_w, "haptics");
dt_end(&dt_w);
dt_end(&dt_w);

dt_begin(&dt_w, "buttons");
dt_prop_u32(&dt_w, "home-button-type", 2);
dt_prop_u32(&dt_w, "opposed-power-vol-buttons", 1);
dt_end(&dt_w);

dt_begin(&dt_w, "options");
dt_end(&dt_w);

dt_pram_reg[0] = PANIC_LOG_BASE;
dt_pram_reg[1] = PANIC_LOG_SIZE;
dt_begin(&dt_w, "pram");
dt_prop(&dt_w, "reg", (const void *)(uintptr_t)dt_pram_reg, sizeof(dt_pram_reg));
dt_end(&dt_w);

dt_begin(&dt_w, "cpus");
{
	uint32_t cpu_id = 0;
	uint32_t boot_core = (uint32_t)((mpidr >> 8) & 0xFFULL);
	dt_add_cpu_node(cpu_id++, boot_core, mpidr, cntfrq, 1);

	for (uint32_t core = 0; core < 8U; core++) {
		uint64_t cand = ((uint64_t)core << 8);
		if (cand == mpidr)
			continue;
		int64_t psci_st = psci_affinity_info(cand);
		if (psci_st == PSCI_AFFINITY_OFF || psci_st == PSCI_NOT_SUPPORTED) {
			dt_add_cpu_node(cpu_id++, core, cand, cntfrq, 0);
		} else {
			print_hex("smp_skip_st  ", ((uint64_t)core << 32) | (uint32_t)psci_st);
		}
	}
	print_hex("smp_cpus     ", cpu_id);
}
dt_end(&dt_w);

dt_ranges[0] = 0;
dt_ranges[1] = IO_BASE;
dt_ranges[2] = IO_SIZE;
dt_gic_reg[0] = GIC_DIST - IO_BASE;
dt_gic_reg[1] = 0x10000ULL;
dt_gic_reg[2] = GIC_REDIST - IO_BASE;
dt_gic_reg[3] = 0x100000ULL;
dt_begin(&dt_w, "arm-io");
dt_prop_str(&dt_w, "device_type", "rmx3511");
dt_prop(&dt_w, "ranges", (const void *)(uintptr_t)dt_ranges, sizeof(dt_ranges));
dt_prop_u32(&dt_w, "#address-cells", 2);
dt_prop_u32(&dt_w, "#size-cells", 2);
dt_begin(&dt_w, "gic");
dt_prop_str(&dt_w, "device_type", "interrupt-controller");
dt_prop_str(&dt_w, "compatible", "arm,gic-v3");
dt_prop(&dt_w, "reg", (const void *)(uintptr_t)dt_gic_reg, sizeof(dt_gic_reg));
dt_end(&dt_w);
dt_end(&dt_w);

dt_end(&dt_w);
printk(KERN_INFO, "[dt3] ADT complete\n");

if (dt_w.overflow || (uint64_t)(dt_w.cur - dt_w.base) > DT_MAX_SIZE) {
printk(KERN_ERR, "[xnu] ADT overflow! halting.\n");
fill_banner(0xffff0000U);
for (;;) __asm__ volatile("wfe");
}
uint32_t dt_len = (uint32_t)(dt_w.cur - dt_w.base);

volatile struct boot_args *ba = (volatile struct boot_args *)(uintptr_t)ba_pa;
aligned_zero((void *)(uintptr_t)ba, PAGE_SIZE_MAX);
ba->revision = 2;
ba->version = 2;
ba->virtBase = KERNEL_VIRT_BASE;
ba->physBase = PHYS_BASE;
ba->memSize = WIN_SIZE - PANIC_LOG_RESERVE;
ba->memSizeActual = WIN_SIZE - PANIC_LOG_RESERVE;
ba->topOfKernelData = top;
ba->video.v_baseAddr = FB_BASE;
ba->video.v_display = 0;
ba->video.v_rowBytes = FB_STRIDE;
ba->video.v_width = FB_WIDTH;
ba->video.v_height = FB_HEIGHT;
ba->video.v_depth = 32;
ba->machineType = 0;
ba->deviceTreeP = dt_pa - slide;
ba->deviceTreeLength = dt_len;
{
static const char cmd[] = "debug=0x8 -v rd=md0 ipc_legacy=1 launchd_unsecure_cache=1 glblit=0 ";
mmio_copy((void *)(uintptr_t)ba->commandLine, cmd, sizeof(cmd));
}
printk(KERN_INFO, "[dt4] boot_args complete\n");

print_hex("dt_pa        ", dt_pa);
print_hex("dt_len       ", dt_len);
print_hex("ba_pa        ", ba_pa);
print_hex("top          ", top);
print_hex("entry_pa     ", entry_pa);
printk(KERN_INFO, "[xnu] flushing caches and dropping EL2 -> EL1...\n");

dcache_clean_poc((uint64_t)(uintptr_t)rmx3511_secondary_trampoline, 512ULL);
dcache_clean_poc(kern_lo, top - kern_lo);
dcache_clean_poc(PANIC_LOG_BASE, PANIC_LOG_SIZE);
delay_sec(2);
drop_el2_and_jump(entry_pa, ba_pa);
}

static struct video_info rmx3511_fb = {
.format = FB_FORMAT_ARGB8888,
.width = FB_WIDTH,
.height = FB_HEIGHT,
.stride = 4,
.address = (void *)(uintptr_t)FB_BASE
};

static const struct device rmx3511_devices[] = {
{ "simplefb", &rmx3511_fb, "fb" },
};

struct board_data board_ops = {
.name = "realme-rmx3511",
.ops = {
.late_init = rmx3511_late_init,
},
.devices = rmx3511_devices,
.num_devices = ARRAY_SIZE(rmx3511_devices),
.quirks = 0
};
