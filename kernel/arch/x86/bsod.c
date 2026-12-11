/* ============================================================================
 * 赫普OS - 蓝屏诊断界面 (BSOD / Diagnostic Report)
 *
 * 设计目标（不只是"屏幕变蓝"，而是可诊断）：
 *   1. STOP CODE : 标准形如 0x0000000E，对应异常号，便于检索与对账
 *   2. 现场快照  : EIP/CS/EFLAGS/ESP/ERR/CR2 —— 定位到指令与地址
 *   3. 近似回溯  : 从崩溃栈扫出落在内核文本区的返回地址
 *   4. 落盘      : 同时写 /crash.log，重启后 crashlog 命令可查
 *   5. 双通道    : 图形(320x200 蓝底白字) + VGA 文本降级 + 串口
 *
 * 显示约定：低分辨率点阵字体不含中文，界面一律用英文，避免乱码。
 * ========================================================================== */

#include <stdint.h>
#include <stddef.h>
#include "bsod.h"
#include "vga.h"
#include "vga_gfx.h"
#include "serial.h"
#include "crashlog.h"

static const char *bsod_exception_names[] = {
    "Division By Zero", "Debug", "NMI Interrupt", "Breakpoint",
    "Overflow", "Bound Range Exceeded", "Invalid Opcode",
    "Device Not Available", "Double Fault", "Coprocessor Overrun",
    "Invalid TSS", "Segment Not Present", "Stack Fault",
    "General Protection Fault", "Page Fault", "Reserved",
    "x87 FPU Error", "Alignment Check", "Machine Check",
    "SIMD FPU Exception", "Virtualization Exception",
    "Reserved", "Reserved", "Reserved", "Reserved",
    "Reserved", "Reserved", "Reserved", "Reserved",
    "Reserved", "Reserved", "Reserved"
};

/* 诊断提示：每个异常一句"该查什么" */
static const char *bsod_hint(uint32_t n)
{
    switch (n) {
    case 0:  return "divide by zero / bad divisor";
    case 1:  return "debug exception (#DB)";
    case 6:  return "invalid opcode: corrupted code or bad jump";
    case 8:  return "double fault: exception inside handler";
    case 11: return "bad segment selector";
    case 12: return "stack overflow or corrupted stack";
    case 13: return "GPF: bad selector / bad ptr / priv violation";
    case 14: return "page fault: CR2 holds faulting address";
    case 17: return "misaligned access on SIMD data";
    default: return "kernel exception";
    }
}

static void bsod_hex32(uint32_t v, char out[11])
{
    static const char digits[] = "0123456789ABCDEF";
    out[0] = '0'; out[1] = 'x';
    for (int i = 0; i < 8; i++)
        out[2 + i] = digits[(v >> (28 - i * 4)) & 0xF];
    out[10] = '\0';
}

static void bsod_stop_code(uint32_t isr, char out[11])
{
    static const char digits[] = "0123456789ABCDEF";
    out[0] = '0'; out[1] = 'x';
    out[2] = '0'; out[3] = '0'; out[4] = '0'; out[5] = '0';
    out[6] = '0'; out[7] = '0';
    out[8] = digits[(isr >> 4) & 0xF];
    out[9] = digits[isr & 0xF];
    out[10] = '\0';
}

static int bsod_walk_stack(uint32_t esp, uint32_t *out, int max)
{
    if (esp < 0x00100000u || esp >= 0x10000000u) return 0;
    int n = 0;
    const uint32_t *sp = (const uint32_t *)(uintptr_t)esp;
    for (int i = 0; i < 96 && n < max; i++) {
        uint32_t v = sp[i];
        if (v >= 0x00010000u && v < 0x001F0000u) out[n++] = v;
    }
    return n;
}

static void bsod_serial_output(const char *reason, uint32_t isr_number,
                               uint32_t error_code, uint32_t eip, uint32_t cs,
                               uint32_t esp, uint32_t cr2, uint32_t eflags)
{
    char hexbuf[11];
    char stopbuf[11];
    uint32_t frames[4];
    int nf;

    bsod_stop_code(isr_number, stopbuf);
    serial_puts(0x3F8, "\r\n=== HEPU OS CRASH (BSOD) ===\r\n");
    serial_puts(0x3F8, "Reason: "); serial_puts(0x3F8, reason);
    serial_puts(0x3F8, "\r\nSTOP: "); serial_puts(0x3F8, stopbuf);
    serial_puts(0x3F8, "\r\nPANIC-"); serial_puts(0x3F8, stopbuf + 8);
    serial_puts(0x3F8, "  Exception: ");
    serial_puts(0x3F8, isr_number < 32 ? bsod_exception_names[isr_number] : "Unknown");
    serial_puts(0x3F8, "\r\n");
    bsod_hex32(error_code, hexbuf); serial_puts(0x3F8, "ERR="); serial_puts(0x3F8, hexbuf);
    bsod_hex32(cr2, hexbuf); serial_puts(0x3F8, " CR2="); serial_puts(0x3F8, hexbuf);
    bsod_hex32(eip, hexbuf); serial_puts(0x3F8, " EIP="); serial_puts(0x3F8, hexbuf);
    bsod_hex32(cs, hexbuf); serial_puts(0x3F8, " CS="); serial_puts(0x3F8, hexbuf);
    bsod_hex32(eflags, hexbuf); serial_puts(0x3F8, " EFLAGS="); serial_puts(0x3F8, hexbuf);
    bsod_hex32(esp, hexbuf); serial_puts(0x3F8, " ESP="); serial_puts(0x3F8, hexbuf);
    crash_nvram_save((uint32_t)isr_number, eip, cr2);
    serial_puts(0x3F8, "\r\nHint: "); serial_puts(0x3F8, bsod_hint(isr_number));
    serial_puts(0x3F8, "\r\n");
    nf = bsod_walk_stack(esp, frames, 4);
    serial_puts(0x3F8, "Stack(near):");
    for (int i = 0; i < nf; i++) {
        bsod_hex32(frames[i], hexbuf);
        serial_puts(0x3F8, " "); serial_puts(0x3F8, hexbuf);
    }
    if (!nf) serial_puts(0x3F8, " (unavailable)");
    serial_puts(0x3F8, "\r\n=== end ===\r\n");
}


/* 强制切回 VGA 80x25 文本模式。
 * 崩溃现场 VGA 可能停在 0x13 图形模式，此时写 0xB8000 完全不显示；
 * 因此蓝屏先无条件重建文本模式(标准 mode 3 寄存器表)，再写 0xB8000。
 * 这条路径不依赖帧缓冲、调色板、pitch —— 只依赖 VGA 端口。 */
static void bsod_force_text_mode(void)
{
    static const uint8_t seq_regs[5]  = {0x03,0x00,0x03,0x00,0x02};
    static const uint8_t crtc_regs[25] = {
        0x5F,0x4F,0x50,0x82,0x55,0x81,0xBF,0x1F,0x00,0x4F,
        0x0D,0x0E,0x00,0x00,0x00,0x00,0x9C,0x8E,0x8F,0x28,
        0x1F,0x96,0xB9,0xA3,0xFF
    };
    static const uint8_t gc_regs[9]   = {0x00,0x00,0x00,0x00,0x00,0x10,0x0E,0x00,0xFF};

#define BO(p,v) __asm__ volatile ("outb %0, %1" :: "a"((uint8_t)(v)), "Nd"((uint16_t)(p)))
#define BI(p)   ({ uint8_t _v; __asm__ volatile ("inb %1, %0" : "=a"(_v) : "Nd"((uint16_t)(p))); _v; })

    /* 0. 先关 Bochs/QEMU VBE：DISPI enable=0，否则传统 VGA 寄存器被 VBE 接管，
     *    切了文本模式也看不到任何字(QEMU -vga std 默认 1920x1080 VBE)。 */
    __asm__ volatile ("outw %0, %%dx" :: "a"((uint16_t)4), "d"((uint16_t)0x1CE));
    __asm__ volatile ("outw %0, %%dx" :: "a"((uint16_t)0), "d"((uint16_t)0x1CF));

    /* 1. 关断 video 输出，复位序列器 */
    BI(0x3DA);
    BO(0x3C4, 0x00); BO(0x3C5, 0x01);
    BO(0x3C4, 0x01); BO(0x3C5, 0x01);

    /* 2. Misc output 选 80x25 彩色文本(0x67) */
    BO(0x3C2, 0x67);

    /* 3. 序列器 */
    for (int i = 0; i < 5; i++) { BO(0x3C4, (uint8_t)i); BO(0x3C5, seq_regs[i]); }

    /* 4. CRTC：先清 CR11(解锁)，再写全表，最后恢复 CR11 */
    BO(0x3D4, 0x11); BO(0x3D5, 0x00);
    for (int i = 0; i < 25; i++) { BO(0x3D4, (uint8_t)i); BO(0x3D5, crtc_regs[i]); }

    /* 5. 图形控制器 */
    for (int i = 0; i < 9; i++) { BO(0x3CE, (uint8_t)i); BO(0x3CF, gc_regs[i]); }

    /* 6. 属性控制器：复位 flip-flop 后写 16 色 + 模式控制 */
    {
        BI(0x3DA);
        for (int i = 0; i < 16; i++) { BO(0x3C0, (uint8_t)i); BO(0x3C0, (uint8_t)i); }
        BO(0x3C0, 0x10); BO(0x3C0, 0x0C);   /* graphics mode off, blink off */
        BO(0x3C0, 0x20);                     /* enable palette */
    }

    /* 7. 恢复序列器，打开 video */
    for (int i = 0; i < 5; i++) { BO(0x3C4, (uint8_t)i); BO(0x3C5, seq_regs[i]); }

#undef BO
#undef BI
}

void bsod_text_mode(const char *reason, uint32_t isr_number,
                    uint32_t error_code, uint32_t eip,
                    uint32_t cs, uint32_t esp)
{
    bsod_text_mode_ex(reason, isr_number, error_code, eip, cs, esp, 0, 0);
}

/* 图形模式绘制：崩溃时若 gfx 已初始化，直接在帧缓冲上画蓝底白字再 flip。
 * 这条路径与桌面同源，QEMU/真机都能看到；文本模式作为 gfx 不可用时的兜底。 */
static void bsod_gfx_draw(uint32_t isr_number, uint32_t error_code,
                          uint32_t eip, uint32_t cs, uint32_t esp,
                          uint32_t cr2, uint32_t eflags)
{
    char hb[11];
    char sb[11];
    int x = 24, y = 48, lh = 30;   /* 3 倍字（8x8 -> 24x24），1920 宽下可读 */

    gfx_fillrect(0, 0, gfx_width, gfx_height, 1);
    gfx_puts_big(x, y, "HEPU OS - DIAGNOSTIC REPORT", 15, 3); y += lh + 8;
    gfx_puts_big(x, y, "-----------------------------------------------", 15, 3); y += lh + 8;
    bsod_stop_code(isr_number, sb);
    gfx_puts_big(x, y, "STOP:   ", 15, 3); gfx_puts_big(x + 8*3*8, y, sb, 15, 3); y += lh;
    gfx_puts_big(x, y, "PANIC-", 15, 3); gfx_puts_big(x + 6*3*8, y, sb + 8, 15, 3); y += lh;
    gfx_puts_big(x, y, "Reason: ", 15, 3);
    gfx_puts_big(x + 8*8*3, y, isr_number < 32 ? bsod_exception_names[isr_number] : "Unknown", 15, 3);
    y += lh + 6;
    gfx_puts_big(x, y, "ERR=", 15, 3); bsod_hex32(error_code, hb); gfx_puts_big(x + 4*8*3, y, hb, 15, 3);
    gfx_puts_big(x + 18*8*3, y, "CR2=", 15, 3); bsod_hex32(cr2, hb); gfx_puts_big(x + 22*8*3, y, hb, 15, 3);
    y += lh;
    gfx_puts_big(x, y, "EIP=", 15, 3); bsod_hex32(eip, hb); gfx_puts_big(x + 4*8*3, y, hb, 15, 3);
    gfx_puts_big(x + 18*8*3, y, "CS=", 15, 3); bsod_hex32(cs, hb); gfx_puts_big(x + 21*8*3, y, hb, 15, 3);
    y += lh;
    gfx_puts_big(x, y, "ESP=", 15, 3); bsod_hex32(esp, hb); gfx_puts_big(x + 4*8*3, y, hb, 15, 3);
    gfx_puts_big(x + 18*8*3, y, "EFL=", 15, 3); bsod_hex32(eflags, hb); gfx_puts_big(x + 22*8*3, y, hb, 15, 3);
    y += lh + 10;
    gfx_puts_big(x, y, "Hint: ", 15, 3); gfx_puts_big(x + 6*8*3, y, bsod_hint(isr_number), 15, 3);
    y += lh + 10;
    gfx_puts_big(x, y, "log: /crash.log   run 'crashlog' after reboot", 15, 3); y += lh;
    gfx_puts_big(x, y, "system halted - please reboot", 15, 3);
    gfx_flip();
}

void bsod_text_mode_ex(const char *reason, uint32_t isr_number,
                       uint32_t error_code, uint32_t eip,
                       uint32_t cs, uint32_t esp, uint32_t cr2, uint32_t eflags)
{
    char hexbuf[11];
    char stopbuf[11];
    uint32_t frames[4];
    int nf;
    (void)reason;

    vga_set_color(VGA_COLOR_WHITE, VGA_COLOR_BLUE);
    vga_clear();
    vga_gotoxy(1, 2);
    vga_puts("HEPU OS DIAGNOSTIC REPORT\n\n");
    bsod_stop_code(isr_number, stopbuf);
    vga_puts("  STOP: "); vga_puts(stopbuf); vga_puts("\n");
    vga_puts("  PANIC-"); vga_puts(stopbuf + 8); vga_puts("\n");
    vga_puts("  Exception: ");
    vga_puts(isr_number < 32 ? bsod_exception_names[isr_number] : "Unknown");
    vga_puts("\n\n  Fault context:\n");
    vga_puts("    ERR = "); bsod_hex32(error_code, hexbuf); vga_puts(hexbuf); vga_puts("\n");
    vga_puts("    EIP = "); bsod_hex32(eip, hexbuf); vga_puts(hexbuf); vga_puts("\n");
    vga_puts("    CS  = "); bsod_hex32(cs, hexbuf); vga_puts(hexbuf); vga_puts("\n");
    vga_puts("    ESP = "); bsod_hex32(esp, hexbuf); vga_puts(hexbuf); vga_puts("\n");
    vga_puts("    CR2 = "); bsod_hex32(cr2, hexbuf); vga_puts(hexbuf); vga_puts("\n");
    vga_puts("    EFL = "); bsod_hex32(eflags, hexbuf); vga_puts(hexbuf); vga_puts("\n\n");
    vga_puts("  Hint: "); vga_puts(bsod_hint(isr_number)); vga_puts("\n\n");
    nf = bsod_walk_stack(esp, frames, 4);
    vga_puts("  Stack (near): ");
    for (int i = 0; i < nf; i++) {
        bsod_hex32(frames[i], hexbuf); vga_puts(hexbuf); vga_puts(" ");
    }
    if (!nf) vga_puts("(unavailable)");
    vga_puts("\n\n  Log saved to /crash.log -- reboot then run: crashlog\n");
    vga_puts("  System halted. Please reboot.\n");
}


void bsod_show(const char *reason, uint32_t isr_number,
               uint32_t error_code, uint32_t eip,
               uint32_t cs, uint32_t esp, uint32_t cr2)
{
    uint32_t eflags = 0;
    __asm__ volatile ("pushf; pop %0" : "=r"(eflags));

    if (cr2 == 0 && isr_number == 14)
        __asm__ volatile ("mov %%cr2, %0" : "=r"(cr2));

    bsod_serial_output(reason, isr_number, error_code, eip, cs, esp, cr2, eflags);
    crashlog_append("bsod", isr_number, isr_number, error_code, eip, cs, esp);

    /* 崩溃现场统一走 VGA 文本模式：先重建 80x25 模式，再写 0xB8000。
     * 理由：崩溃时 VGA 可能停在 0x13 图形模式/寄存器已损坏，图形路径
     * (back_buffer+flip) 依赖 pitch/调色板，实测会丢字；文本模式只依赖
     * VGA 端口，是最可靠的"最后一块屏"。 */
    /* gfx 可用时直接走图形绘制，绝不能先 force_text_mode ——
     * 那一步会 DISPI disable 关掉 VBE，显示表面退回 720x400 文本模式，
     * 之后往 LFB 写什么都没人看得到（实测全黑）。 */
    if (gfx_width > 0 && gfx_height > 0 && gfx_fb_addr) {
        bsod_gfx_draw(isr_number, error_code, eip, cs, esp, cr2, eflags);
    } else {
        bsod_force_text_mode();
        bsod_text_mode_ex(reason, isr_number, error_code, eip, cs, esp, cr2, eflags);
    }

    for (;;) __asm__ volatile ("cli; hlt");
}

/* shell `bsod` 命令：现场构造一次 Page Fault 并走完整蓝屏链路。
 * 这是"诊断程序可自证"的入口 —— 不用改代码、不用等真崩溃，
 * 敲一条命令就能验证 蓝屏渲染 / 串口字段 / crashlog 三处。 */
void cmd_bsod(void)
{
    uint32_t eip, cs, esp;
    __asm__ volatile ("mov %%cs, %0" : "=r"(cs));
    __asm__ volatile ("mov %%esp, %0" : "=r"(esp));
    __asm__ volatile ("call 1f\n1:\tpopl %0" : "=r"(eip));
    serial_puts(0x3F8, "[BSOD] self-test requested from shell\n");
    bsod_show("user-requested BSOD self-test", 14, 0x2, eip, cs, esp, 0xDEADB000);
}

/* 2026-11-19: 32 位自检入口（对应 64 位的 diag_selftest64）。
 * 不做会停机的事，只检查零件是否齐全，供镜像启动时按标记文件触发。 */

/* === 2026-11-19: 崩溃摘要跨重启（CMOS NVRAM，对齐 64 位 9352803） ===
 * 崩溃时不能碰 ext2（会再次 GPF halt），所以走纯端口 IO 的 CMOS。
 * 布局从 0x50 起：magic(4) stop(4) eip(4) cr2(4) = 16 字节。
 * 注意 0x30/0x31 不能用 —— 0x31 是 BIOS 的"扩展内存大小"，reset 时会被重写。 */
#define CRASH_NV_MAGIC 0x53415243u   /* 'CRAS' */
#define CRASH_NV_BASE  0x50

static void ccmos_write(uint8_t reg, uint8_t val)
{
    __asm__ volatile ("outb %%al, %%dx" : : "a"(reg), "d"((uint16_t)0x70));
    __asm__ volatile ("outb %%al, %%dx" : : "a"(val), "d"((uint16_t)0x71));
}

static uint8_t ccmos_read(uint8_t reg)
{
    uint8_t v;
    __asm__ volatile ("outb %%al, %%dx" : : "a"(reg), "d"((uint16_t)0x70));
    __asm__ volatile ("inb %%dx, %%al" : "=a"(v) : "d"((uint16_t)0x71));
    return v;
}

static void nv_put32(uint8_t off, uint32_t v)
{
    int i;
    for (i = 0; i < 4; i++) ccmos_write((uint8_t)(CRASH_NV_BASE + off + i), (uint8_t)(v >> (8 * i)));
}
static uint32_t nv_get32(uint8_t off)
{
    uint32_t v = 0; int i;
    for (i = 0; i < 4; i++) v |= (uint32_t)ccmos_read((uint8_t)(CRASH_NV_BASE + off + i)) << (8 * i);
    return v;
}

void crash_nvram_save(uint32_t stop, uint32_t eip, uint32_t cr2)
{
    nv_put32(0, CRASH_NV_MAGIC);
    nv_put32(4, stop);
    nv_put32(8, eip);
    nv_put32(12, cr2);
}

int crash_nvram_load(uint32_t *stop, uint32_t *eip, uint32_t *cr2)
{
    if (nv_get32(0) != CRASH_NV_MAGIC) return 0;
    if (stop) *stop = nv_get32(4);
    if (eip)  *eip  = nv_get32(8);
    if (cr2)  *cr2  = nv_get32(12);
    return 1;
}

void crash_nvram_clear(void)
{
    nv_put32(0, 0);
    nv_put32(4, 0);
    nv_put32(8, 0);
    nv_put32(12, 0);
}


static void nv_puts_hex(uint32_t v)
{
    extern void serial_puts(uint16_t, const char *);
    char buf[11];
    int i;
    const char *h = "0123456789abcdef";
    buf[0] = '0'; buf[1] = 'x';
    for (i = 0; i < 8; i++) buf[2 + i] = h[(v >> (28 - 4 * i)) & 0xF];
    buf[10] = 0;
    serial_puts(0x3F8, buf);
}

/* 开机横幅：上次是不是异常停的 */
void crash_nvram_print_banner(void)
{
    extern void serial_puts(uint16_t, const char *);
    uint32_t s = 0, r = 0, c = 0;
    if (!crash_nvram_load(&s, &r, &c)) return;
    serial_puts(0x3F8, "[CRASH-LAST] previous abnormal halt: STOP=");
    nv_puts_hex(s);
    serial_puts(0x3F8, " eip=");
    nv_puts_hex(r);
    serial_puts(0x3F8, " cr2=");
    nv_puts_hex(c);
    serial_puts(0x3F8, "\n");
    crash_nvram_clear();
}


/* 2026-11-19: CMOS 编解码自检 —— 不需要真崩溃、不需要 reset，
 * 写一组测试值再读回比对，验的是编解码本身对不对。 */
int crash_nvram_selftest(void)
{
    extern void serial_puts(uint16_t, const char *);
    uint32_t s0 = 0, r0 = 0, c0 = 0;
    int had = crash_nvram_load(&s0, &r0, &c0);
    uint32_t s = 0, r = 0, c = 0;
    int ok;

    crash_nvram_save(0xA5A5A5A5u, 0x12345678u, 0xDEADBEEFu);
    ok = crash_nvram_load(&s, &r, &c) && s == 0xA5A5A5A5u && r == 0x12345678u && c == 0xDEADBEEFu;
    if (!ok) {
        serial_puts(0x3F8, "[NV-SELFTEST] readback mismatch: stop=");
        nv_puts_hex(s); serial_puts(0x3F8, " eip=");
        nv_puts_hex(r); serial_puts(0x3F8, " cr2=");
        nv_puts_hex(c); serial_puts(0x3F8, "\n");
    }
    /* 恢复原值，别把上一次的真摘要冲掉 */
    if (had) crash_nvram_save(s0, r0, c0);
    else crash_nvram_clear();
    return ok ? 0 : -1;
}

void diag_selftest32(void)
{
    extern void serial_puts(uint16_t, const char *);
    extern int ext2_mounted;
    int pass = 0, fail = 0;
    int i, named = 0;

    serial_puts(0x3F8, "\r\n[DIAG32] ===== HepuOS 32-bit self-test =====\r\n");

    /* 1. 串口通道 */
    serial_puts(0x3F8, "[DIAG32] 1. serial channel: PASS\r\n");
    pass++;

    /* 2. 异常名表覆盖 32/32 */
    for (i = 0; i < 32; i++) {
        if (bsod_exception_names[i] && bsod_exception_names[i][0]) named++;
    }
    serial_puts(0x3F8, "[DIAG32] 2. exception names: ");
    if (named == 32) { serial_puts(0x3F8, "PASS (32/32)\r\n"); pass++; }
    else { serial_puts(0x3F8, "FAIL ("); serial_puts(0x3F8, "incomplete)\r\n"); fail++; }

    /* 3. STOP 码定长 */
    {
        char sb[11];
        bsod_stop_code(14, sb);
        serial_puts(0x3F8, "[DIAG32] 3. stop code format: ");
        if (sb[0] == '0' && strlen(sb) == 10) { serial_puts(0x3F8, "PASS\r\n"); pass++; }
        else { serial_puts(0x3F8, "FAIL\r\n"); fail++; }
    }

    /* 4. ext2 已挂载 */
    serial_puts(0x3F8, "[DIAG32] 4. ext2 mounted: ");
    if (ext2_mounted) { serial_puts(0x3F8, "PASS\r\n"); pass++; }
    else { serial_puts(0x3F8, "FAIL\r\n"); fail++; }

    /* 5. CMOS 崩溃摘要编解码往返 */
    {
        extern int crash_nvram_selftest(void);
        serial_puts(0x3F8, "[DIAG32] 5. crash nvram r/w: ");
        if (crash_nvram_selftest() == 0) { serial_puts(0x3F8, "PASS\r\n"); pass++; }
        else { serial_puts(0x3F8, "FAIL\r\n"); fail++; }
    }

    serial_puts(0x3F8, "[DIAG32] RESULT: ");
    serial_puts(0x3F8, fail == 0 ? "PASS" : "FAIL");
    serial_puts(0x3F8, "\r\n");
}
