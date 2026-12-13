/* x86（32 位）架构移植点实现（见 kernel/include/arch_port.h） */
#include "arch_port.h"

extern void vga_puts(const char *s);

uint64_t arch_ticks(void)
{
    uint32_t a, d;
    __asm__ volatile("rdtsc" : "=a"(a), "=d"(d));
    return ((uint64_t)d << 32) | a;
}

void arch_console_puts(const char *s)
{
    vga_puts(s);
}

/* 见 arch_port_x86_64.c 同名函数: 依次试 Q35/i440fx/VBox 三个 PM1a 端口 */
int arch_poweroff_try(void)
{
    /* PM1_CNT 是 16 位寄存器: 必须 outw, 用 outl 写 32 位很多实现直接忽略。
     * SLP_TYP 取值各机器不同(QEMU piix4 是 0, 部分 ACPI 表给 5), 依次试 0..7。 */
    uint16_t ports[3] = { 0x604, 0xB004, 0x4004 };
    for (int i = 0; i < 3; i++) {
        for (uint16_t typ = 0; typ < 8; typ++) {
            uint16_t v = (uint16_t)(0x2000u | (typ << 10));
            __asm__ volatile("outw %0, %1" :: "a"(v), "d"(ports[i]) : "memory");
            for (volatile uint32_t k = 0; k < 50000u; k++)
                __asm__ volatile("pause");
        }
    }
    return 0;
}

void arch_poweroff(void)
{
    arch_poweroff_try();
    for (;;) __asm__ volatile("hlt");
}
