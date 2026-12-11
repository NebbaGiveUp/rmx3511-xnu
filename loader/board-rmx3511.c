/* SPDX-License-Identifier: GPL-2.0 */
#include <stdint.h>
#include <board.h>
#include <util.h>
#include <drivers/framework.h>
#include <lib/simplefb.h>
#include <lib/debug.h>

#define READ_SYSREG(reg) ({ uint64_t _v; __asm__ volatile("mrs %0, " #reg : "=r" (_v)); _v; })

static void hex64(uint64_t val, char out[19])
{
static const char hex[] = "0123456789abcdef";
out[0] = hex[0];
out[1] = "x"[0];
for (int i = 0; i < 16; i++)
out[2 + i] = hex[(val >> (60 - i * 4)) & 0xf];
out[18] = 0;
}

static void print_reg(const char *name, uint64_t val)
{
char buf[19];
hex64(val, buf);
printk(KERN_INFO, "[probe] %s = %s\n", name, buf);
}

static int rmx3511_late_init(void)
{
volatile uint32_t *fb = (volatile uint32_t *)0x9e000000UL;
for (uint32_t i = 0; i < 1080 * 120; i++)
fb[i] = 0xff00ff00u;
__asm__ volatile("dsb sy" ::: "memory");

printk(KERN_INFO, "\n\n\n\n\n\n=== RMX3511 XNU STAGE 1 PROBE ===\n");
print_reg("CurrentEL     ", READ_SYSREG(currentel) >> 2);
print_reg("CNTFRQ_EL0    ", READ_SYSREG(cntfrq_el0));
print_reg("MPIDR_EL1     ", READ_SYSREG(mpidr_el1));
print_reg("MIDR_EL1      ", READ_SYSREG(midr_el1));
print_reg("ID_AA64MMFR0  ", READ_SYSREG(id_aa64mmfr0_el1));
print_reg("ID_AA64ISAR1  ", READ_SYSREG(id_aa64isar1_el1));

for (;;)
__asm__ volatile("wfe");
return 0;
}

static struct video_info rmx3511_fb = {
.format = FB_FORMAT_ARGB8888,
.width = 1080,
.height = 2408,
.stride = 4,
.address = (void *)0x9e000000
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
