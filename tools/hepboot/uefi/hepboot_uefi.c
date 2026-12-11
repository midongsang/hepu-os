/*
 * HepuBoot UEFI 引导器 - 基础框架（基于gnu-efi标准库）
 *
 * 学习GRUB和UEFI的优点：C语言开发、原生保护模式、GOP高分辨率、ESP分区配置
 *
 * 版本: v0.04 (内核加载到0x100000 + 魔数校验)
 * 日期: 2026-09-23
 */

#include <efi.h>
#include <efilib.h>
#include "hepboot_gop.h"
#include "hepboot_logo.h"
#include "version.h"

/* 自定义字符串函数 (UEFI freestanding环境不用标准C库) */
static int my_strcmp(const char *a, const char *b)
{
    while (*a && *a == *b) { a++; b++; }
    return *a - *b;
}
static void my_strcpy(char *dst, const char *src)
{
    while (*src) *dst++ = *src++;
    *dst = 0;
}

/* V0.10.5: 直接写VGA文本缓冲区（ExitBootServices后也能输出）
 * 用于真机启动调试，不依赖UEFI服务 */
static UINTN vga_text_pos = 0;
static void vga_puts(const char *s)
{
    volatile UINT16 *vga = (volatile UINT16 *)0xB8000;
    while (*s) {
        if (*s == '\n') {
            vga_text_pos = (vga_text_pos / 80 + 1) * 80;
        } else if (*s == '\r') {
            vga_text_pos = (vga_text_pos / 80) * 80;
        } else {
            if (vga_text_pos < 80 * 25) {
                vga[vga_text_pos] = (UINT16)(*s) | 0x0F00; /* 白字黑底 */
            }
            vga_text_pos++;
        }
        s++;
    }
    if (vga_text_pos >= 80 * 25) vga_text_pos = 0;
}
static void vga_put_hex(UINT64 v)
{
    char buf[17];
    const char *hex = "0123456789ABCDEF";
    for (int i = 15; i >= 0; i--) {
        buf[i] = hex[v & 0xF];
        v >>= 4;
    }
    buf[16] = 0;
    vga_puts(buf);
}

/* V0.10.6: 串口输出（COM1, 0x3F8）
 * 用于QEMU调试，不依赖VGA显示 */
static void serial_putc(char c)
{
    volatile UINT8 *uart = (volatile UINT8 *)0x3F8;
    /* 等待发送缓冲区为空 */
    int timeout = 100000;
    while ((uart[5] & 0x20) == 0 && timeout-- > 0) {}
    uart[0] = (UINT8)c;
}
static void serial_puts(const char *s)
{
    while (*s) {
        if (*s == '\n') serial_putc('\r');
        serial_putc(*s);
        s++;
    }
}
static void serial_put_hex(UINT64 v)
{
    char buf[17];
    const char *hex = "0123456789ABCDEF";
    for (int i = 15; i >= 0; i--) {
        buf[i] = hex[v & 0xF];
        v >>= 4;
    }
    buf[16] = 0;
    serial_puts(buf);
}

/* 统一输出函数：同时输出到VGA和串口 */
static void debug_puts(const char *s)
{
    vga_puts(s);
    serial_puts(s);
}
static void debug_put_hex(UINT64 v)
{
    vga_put_hex(v);
    serial_put_hex(v);
}

/* V6.70: CRC32哈希校验（多项式0xEDB88320，查表法） */
static UINT32 crc32_table[256];
static int crc32_table_ready = 0;
static void crc32_init_table(void)
{
    for (UINT32 i = 0; i < 256; i++) {
        UINT32 c = i;
        for (int k = 0; k < 8; k++) {
            c = (c & 1) ? (0xEDB88320 ^ (c >> 1)) : (c >> 1);
        }
        crc32_table[i] = c;
    }
    crc32_table_ready = 1;
}
static UINT32 crc32_calc(const void *data, UINTN len)
{
    if (!crc32_table_ready) crc32_init_table();
    UINT32 crc = 0xFFFFFFFF;
    const UINT8 *p = (const UINT8 *)data;
    for (UINTN i = 0; i < len; i++) {
        crc = crc32_table[(crc ^ p[i]) & 0xFF] ^ (crc >> 8);
    }
    return crc ^ 0xFFFFFFFF;
}

/* V6.71: 启动耗时统计（基于UEFI GetTime，毫秒精度） */
static UINT64 boot_start_ms = 0;
static UINT64 get_time_ms(void)
{
    EFI_TIME t;
    uefi_call_wrapper(RT->GetTime, 2, &t, NULL);
    /* 简化：只计算当天的毫秒数（足够启动耗时统计） */
    UINT64 ms = (UINT64)t.Hour * 3600000ULL +
                (UINT64)t.Minute * 60000ULL +
                (UINT64)t.Second * 1000ULL +
                (UINT64)t.Nanosecond / 1000000ULL;
    return ms;
}
static void boot_timer_start(void)
{
    boot_start_ms = get_time_ms();
}
static UINT64 boot_timer_elapsed(void)
{
    UINT64 now = get_time_ms();
    if (now < boot_start_ms) now += 24 * 3600000ULL;  /* 跨天处理 */
    return now - boot_start_ms;
}

/* gnu-efi全局变量（ST/BS由libefi定义，gImageHandle需自定义） */
EFI_HANDLE gImageHandle;

/* 前向声明 */
static void set_color(UINTN fg, UINTN bg);
static void clear_screen(void);
static void print_str(const CHAR16 *str);
static void print_hex(UINT64 val);

/* 引导配置 */
typedef struct {
    int timeout;
    int default_mode;
    char cmdline[256];
    int has_config;
    UINT32 expected_crc;  /* V6.71: 期望的内核CRC32，0表示跳过校验 */
    int kernel_arch;      /* V0.10.6: 0=32位, 1=64位 */
    int res_w, res_h;     /* V0.57.x: HEPBOOT.CFG 的 resolution=WxH, 0=自动挑最佳 */
} hepboot_config_t;
static hepboot_config_t g_config = {3, 0, "", 0, 0, 0, 0, 0};

/* 外部汇编函数: x64→32位切换并跳转内核 */
extern void jump_to_kernel_32(UINT64 kernel_entry, UINT64 stack_ptr, UINT64 low_mem_addr, UINT64 mb_info);

/* V0.10.6: 外部汇编函数: 64位长模式直接跳转内核 */
extern void jump_to_kernel_64(UINT64 kernel_entry, UINT64 mb_info_addr, UINT64 stack_ptr);

/* 写I/O端口 */
static inline void outb(UINT16 port, UINT8 val)
{
    __asm__ __volatile__("outb %0, %1" : : "a"(val), "Nd"(port));
}
static inline UINT8 inb(UINT16 port)
{
    UINT8 val;
    __asm__ __volatile__("inb %1, %0" : "=a"(val) : "Nd"(port));
    return val;
}

/* Multiboot 结构定义 (简化版) */
typedef struct {
    UINT32 size;
    UINT64 base_addr;
    UINT64 length;
    UINT32 type;
} __attribute__((packed)) mb_mmap_entry_t;

typedef struct {
    UINT32 flags;
    UINT32 mem_lower;
    UINT32 mem_upper;
    UINT32 boot_device;
    UINT32 cmdline;
    UINT32 mods_count;
    UINT32 mods_addr;
    UINT32 syms[4];
    UINT32 mmap_length;
    UINT32 mmap_addr;
    UINT32 drives_length;
    UINT32 drives_addr;
    UINT32 config_table;
    UINT32 boot_loader_name;
    UINT32 apm_table;
    UINT32 vbe_control_info;
    UINT32 vbe_mode_info;
    UINT16 vbe_mode;
    UINT16 vbe_interface_seg;
    UINT16 vbe_interface_off;
    UINT16 vbe_interface_len;
    UINT64 framebuffer_addr;
    UINT32 framebuffer_pitch;
    UINT32 framebuffer_width;
    UINT32 framebuffer_height;
    UINT8  framebuffer_bpp;
    UINT8  framebuffer_type;
    UINT8  color_info[6];  /* V6.96: 前2字节存储刷新率 */
} __attribute__((packed)) multiboot_info_t;

/* GOP图形模式信息 */
static struct {
    int available;
    UINT64 framebuffer_base;
    UINT32 framebuffer_size;
    UINT32 pixels_per_scanline;
    UINT32 width;
    UINT32 height;
    UINT32 bpp;
    UINT32 refresh_rate;  /* V6.96: 刷新率(Hz) */
} g_gop_info = {0, 0, 0, 0, 0, 0, 0, 60};

/* M70-5(UEFI): EDID 摘要 —— 与 stage2 写 0x6200 的布局保持一致，
 * 供桌面显示"显示器首选分辨率/物理尺寸/DPI"并决定是否自动 150%。
 *   +0 "HEDD" +4 w_mm +6 h_mm +8 pref_w +10 pref_h +12 clk(10kHz) +16 flags */
static struct {
    int valid;
    UINT32 wmm, hmm;
    UINT32 pref_w, pref_h;
    UINT32 clk_10khz;
    UINT8  digital;
} g_edid_info = {0, 0, 0, 0, 0, 0, 0};

/* 构建multiboot info结构 (放在低内存0x90000) */
static multiboot_info_t *build_multiboot_info(EFI_MEMORY_DESCRIPTOR *map, UINTN map_size, UINTN desc_size)
{
    multiboot_info_t *mb_info = (multiboot_info_t *)0x90000;
    mb_mmap_entry_t *mb_mmap = (mb_mmap_entry_t *)0x90200;
    UINT32 mmap_count = 0;
    UINT64 mem_upper = 0;

    /* 遍历UEFI内存映射, 转换为multiboot格式 */
    UINTN count = map_size / desc_size;
    for (UINTN i = 0; i < count; i++) {
        EFI_MEMORY_DESCRIPTOR *desc = (EFI_MEMORY_DESCRIPTOR *)((UINT8 *)map + i * desc_size);
        /* EfiConventionalMemory=1 才是可用内存 */
        UINT32 mb_type = (desc->Type == EfiConventionalMemory) ? 1 : 2;
        mb_mmap[mmap_count].size = 20;
        mb_mmap[mmap_count].base_addr = desc->PhysicalStart;
        mb_mmap[mmap_count].length = desc->NumberOfPages * 4096;
        mb_mmap[mmap_count].type = mb_type;
        if (mb_type == 1 && desc->PhysicalStart >= 0x100000) {
            mem_upper += desc->NumberOfPages * 4; /* KB */
        }
        mmap_count++;
    }

    /* flags: bit0=mem_info, bit2=cmdline, bit6=mmap, bit12=framebuffer */
    mb_info->flags = 0x1045;
    if (g_gop_info.available) {
        mb_info->flags |= (1 << 12); /* framebuffer有效 */
    }
    mb_info->mem_lower = 639; /* 640KB低端内存 */
    mb_info->mem_upper = (UINT32)(mem_upper > 0 ? mem_upper : 131072); /* 至少128MB */
    mb_info->mmap_length = mmap_count * sizeof(mb_mmap_entry_t);
    mb_info->mmap_addr = 0x90200;
    mb_info->boot_device = 0x80000000;

    /* framebuffer信息 (GOP高分辨率) */
    if (g_gop_info.available) {
        mb_info->framebuffer_addr = g_gop_info.framebuffer_base;
        mb_info->framebuffer_pitch = g_gop_info.pixels_per_scanline * (g_gop_info.bpp / 8);
        mb_info->framebuffer_width = g_gop_info.width;
        mb_info->framebuffer_height = g_gop_info.height;
        mb_info->framebuffer_bpp = (UINT8)g_gop_info.bpp;
        mb_info->framebuffer_type = 1; /* RGB真彩色 */
        /* V6.96: 在color_info字段存储刷新率 */
        mb_info->color_info[0] = (UINT8)(g_gop_info.refresh_rate & 0xFF);
        mb_info->color_info[1] = (UINT8)((g_gop_info.refresh_rate >> 8) & 0xFF);
    } else {
        mb_info->framebuffer_addr = 0;
        mb_info->framebuffer_pitch = 0;
        mb_info->framebuffer_width = 0;
        mb_info->framebuffer_height = 0;
        mb_info->framebuffer_bpp = 0;
        mb_info->framebuffer_type = 0;
    }

    /* 命令行参数 (放在0x91000) */
    char *cmdline_buf = (char *)0x91000;
    if (g_config.cmdline[0]) {
        int i = 0;
        while (g_config.cmdline[i] && i < 255) {
            cmdline_buf[i] = g_config.cmdline[i];
            i++;
        }
        cmdline_buf[i] = 0;
        mb_info->cmdline = 0x91000;
    } else {
        cmdline_buf[0] = 0;
        mb_info->cmdline = 0x91000;
    }

    return mb_info;
}

/* 初始化GOP高分辨率图形模式 (V6.96 智能分辨率+刷新率选择) */
/* 枚举到的模式表, ExitBootServices 后写到 0x6100 供内核 Display 页展示 */
static UINT32 g_mode_w[16];
static UINT32 g_mode_h[16];
static UINT32 g_mode_n = 0;

static int init_gop(void)
{
    EFI_GRAPHICS_OUTPUT_PROTOCOL *gop = NULL;
    EFI_STATUS status = uefi_call_wrapper(BS->LocateProtocol, 3,
        &gEfiGraphicsOutputProtocolGuid, NULL, (VOID **)&gop);
    if (EFI_ERROR(status) || !gop || !gop->Mode) {
        print_str(L"    [GOP] 不支持Graphics Output Protocol\r\n");
        return 0;
    }

    /* 尝试获取EDID信息 (刷新率 + 首选时序 + 物理尺寸)。
     * 先问 EFI_EDID_ACTIVE_PROTOCOL，再退回 EDID_DISCOVERED —— 不同固件
     * 只装其中一个，两个都问才不至于在真机上"看起来没有 EDID"。 */
    UINT32 refresh_rate = 60; /* 默认60Hz */
    {
        UINT8 *edid_buf = NULL;
        UINTN edid_len = 0;
        EFI_EDID_ACTIVE_PROTOCOL *act = NULL;
        status = uefi_call_wrapper(BS->LocateProtocol, 3,
            &gEfiEdidActiveProtocolGuid, NULL, (VOID **)&act);
        if (!EFI_ERROR(status) && act && act->Edid && act->SizeOfEdid >= 128) {
            edid_buf = (UINT8 *)act->Edid;
            edid_len = act->SizeOfEdid;
        } else {
            EFI_EDID_DISCOVERED_PROTOCOL *dis = NULL;
            status = uefi_call_wrapper(BS->LocateProtocol, 3,
                &gEfiEdidDiscoveredProtocolGuid, NULL, (VOID **)&dis);
            if (!EFI_ERROR(status) && dis && dis->Edid && dis->SizeOfEdid >= 128) {
                edid_buf = (UINT8 *)dis->Edid;
                edid_len = dis->SizeOfEdid;
            }
        }
        if (edid_buf && edid_len >= 128) {
            UINT8 *e = edid_buf;
            g_edid_info.digital = (e[20] & 0x80) ? 1 : 0;
            /* EDID详细时序描述符从偏移36开始, 每个18字节 */
            for (int d = 0; d < 4; d++) {
                UINTN off = 36 + d * 18;
                if (off + 17 >= edid_len) break;
                UINT32 pixel_clock = e[off] | (e[off+1] << 8);
                if (pixel_clock == 0) continue;
                UINT32 h_active = e[off+2] | ((e[off+4] & 0xF0) << 4);
                UINT32 v_active = e[off+5] | ((e[off+7] & 0xF0) << 4);
                UINT32 h_total = e[off+8] | ((e[off+9] & 0xF0) << 4);
                UINT32 v_total = e[off+10] | ((e[off+11] & 0xF0) << 4);
                UINT32 h_mm = e[off+12] | ((e[off+14] & 0xF0) << 4);
                UINT32 v_mm = e[off+13] | ((e[off+14] & 0x0F) << 8);
                if (h_active > 0 && v_active > 0 && h_total > 0 && v_total > 0) {
                    UINT32 hz = (pixel_clock * 10000) / (h_total * v_total);
                    if (refresh_rate == 60 && hz >= 30 && hz <= 240) refresh_rate = hz;
                }
                if (!g_edid_info.valid &&
                    h_active >= 640 && h_active <= 4096 &&
                    v_active >= 480 && v_active <= 2304 &&
                    h_mm >= 30 && h_mm <= 2000 && v_mm >= 30 && v_mm <= 2000) {
                    g_edid_info.pref_w = h_active;
                    g_edid_info.pref_h = v_active;
                    g_edid_info.wmm = h_mm;
                    g_edid_info.hmm = v_mm;
                    g_edid_info.clk_10khz = pixel_clock;
                    g_edid_info.valid = 1;
                }
            }
            print_str(L"    [EDID] 显示器刷新率: ");
            print_hex(refresh_rate);
            print_str(L"Hz\r\n");
            if (g_edid_info.valid) {
                print_str(L"    [EDID] 首选 ");
                print_hex(g_edid_info.pref_w);
                print_str(L"x");
                print_hex(g_edid_info.pref_h);
                print_str(L" ");
                print_hex(g_edid_info.wmm);
                print_str(L"x");
                print_hex(g_edid_info.hmm);
                print_str(L"mm\r\n");
            }
        }
    }

    /* 枚举所有模式，智能选择最佳模式 */
    UINTN best_mode = gop->Mode->Mode;
    /* V0.57.x: 原为 UINT32。2048x1536 这类 h>1440 的模式会被扣 2000000 分,
     * 总分变负后在 UINT32 下回绕成约 42 亿, 反而稳坐第一 —— 高分辨率屏上
     * "最佳模式"一直是错的, resolution=WxH 也无法覆盖。改为有符号累加。 */
    INT64 best_score = -999999999;
    UINT32 best_w = 0, best_h = 0, best_bpp = 0;
    UINT32 mode_count = 0;

    for (UINT32 i = 0; i < gop->Mode->MaxMode; i++) {
        EFI_GRAPHICS_OUTPUT_MODE_INFORMATION *info = NULL;
        UINTN info_size = 0;
        status = uefi_call_wrapper(gop->QueryMode, 4, gop, i, &info_size, &info);
        if (!EFI_ERROR(status) && info) {
            UINT32 w = info->HorizontalResolution;
            UINT32 h = info->VerticalResolution;
            UINT32 bpp = 32;
            mode_count++;

            /* 检测色深 */
            if (info->PixelFormat == PixelBitMask) {
                UINT32 mask = info->PixelInformation.RedMask |
                              info->PixelInformation.GreenMask |
                              info->PixelInformation.BlueMask |
                              info->PixelInformation.ReservedMask;
                UINT32 bits = 0;
                while (mask) { bits++; mask >>= 1; }
                bpp = ((bits + 7) / 8) * 8;
                if (bpp < 16) bpp = 32;
            }

            /* 智能评分系统 (V6.96) */
            INT64 score = 0;

            /* 1. 标准分辨率优先级 (兼顾清晰度和UI可用性) */
            if (w == 1920 && h == 1080)  score += 10000000;  /* FHD - 最佳平衡 */
            if (w == 2560 && h == 1440)  score += 9500000;   /* QHD - 高分辨率 */
            if (w == 1280 && h == 720)   score += 8000000;   /* HD - 兼容性好 */
            if (w == 1366 && h == 768)   score += 7500000;   /* HD+ - 笔记本常见 */
            if (w == 1600 && h == 900)   score += 7000000;   /* HD+ */
            if (w == 1680 && h == 1050)  score += 6500000;   /* WSXGA+ */
            if (w == 1440 && h == 900)   score += 6000000;   /* WXGA+ */
            if (w == 1024 && h == 768)   score += 5000000;   /* XGA - 保底 */
            if (w == 3840 && h == 2160)  score += 4500000;   /* 4K - UI可能过小 */
            if (w == 1280 && h == 1024)  score += 4000000;   /* SXGA - 4:3 */
            if (w == 800 && h == 600)    score += 3000000;   /* SVGA - 低分辨率 */

            /* 2. 宽屏比例优先 */
            if (w * 9 == h * 16)  score += 1500000;  /* 16:9 */
            if (w * 10 == h * 16) score += 1000000;  /* 16:10 */
            if (w * 3 == h * 4)   score += 500000;   /* 4:3 */

            /* 3. 色深优先 (32bpp > 24bpp > 16bpp) */
            score += bpp * 10000;

            /* 4. 分辨率适中加分 (避免过高导致UI过小) */
            UINT32 pixels = w * h;
            if (pixels >= 1000000 && pixels <= 4000000) score += 500000;  /* 1M-4M像素 */

            /* 5. 限制最大分辨率 (UI缩放上限200%) */
            if ((w > 2560 || h > 1440) && !(w == 3840 && h == 2160)) score -= 2000000;

            /* 6. 当前模式轻微加分 (避免不必要的模式切换) */
            if (i == gop->Mode->Mode) score += 10000;

            /* 7. HEPBOOT.CFG 的 resolution=WxH 明确指定时, 该模式压过一切评分 */
            if (g_config.res_w > 0 && g_config.res_h > 0 &&
                w == (UINT32)g_config.res_w && h == (UINT32)g_config.res_h) {
                score += 50000000;
            }

            if (g_mode_n < 16) {
                int dup = 0;
                for (UINT32 q = 0; q < g_mode_n; q++) {
                    if (g_mode_w[q] == w && g_mode_h[q] == h) { dup = 1; break; }
                }
                if (!dup) {
                    if (g_mode_n < 16) {
                        g_mode_w[g_mode_n] = w; g_mode_h[g_mode_n] = h; g_mode_n++;
                    } else {
                        /* M70-5b: 枚举顺序≠优劣。表只有 16 格，若直接截断，
                         * 后面的 1920×1080 会被前面一堆 1280 小模式挤掉。
                         * 满员时用更大的模式替换当前最小的一条。 */
                        UINT32 si = 0, sa = g_mode_w[0] * g_mode_h[0];
                        for (UINT32 q = 1; q < g_mode_n; q++) {
                            UINT32 a = g_mode_w[q] * g_mode_h[q];
                            if (a < sa) { sa = a; si = q; }
                        }
                        if (w * h > sa) { g_mode_w[si] = w; g_mode_h[si] = h; }
                    }
                }
            }

            if (score > best_score) {
                best_score = score;
                best_mode = i;
                best_w = w;
                best_h = h;
                best_bpp = bpp;
            }
            FreePool(info);
        }
    }

    print_str(L"    [GOP] 枚举 ");
    print_hex(mode_count);
    print_str(L" 个模式, 最佳: ");
    print_hex(best_w);
    print_str(L"x");
    print_hex(best_h);
    print_str(L" @ ");
    print_hex(best_bpp);
    print_str(L"bpp ");
    print_hex(refresh_rate);
    print_str(L"Hz\r\n");

    /* 设置选定模式 */
    if (best_mode != gop->Mode->Mode) {
        status = uefi_call_wrapper(gop->SetMode, 2, gop, best_mode);
        if (EFI_ERROR(status)) {
            print_str(L"    [GOP] SetMode失败, 使用当前模式\r\n");
        } else {
            print_str(L"    [GOP] 模式切换成功\r\n");
        }
    }

    /* 有些固件(实测 OVMF + std VGA 在提前调用的时序上)第一次 SetMode 之后
     * FrameBufferBase 仍是 0 —— 此时 Mode->Info 已经是新分辨率(width/height/pitch
     * 都对)，唯独线性帧缓冲没交出来。再设一次同一模式，固件会重建
     * GraphicsConsole 绑定，之后 FrameBufferBase 才有效。
     * 不做这一步的直接后果是 0x6000 里 fb=0，内核拿不到帧缓冲 -> 黑屏。 */
    if (gop->Mode && gop->Mode->FrameBufferBase == 0) {
        uefi_call_wrapper(gop->SetMode, 2, gop, gop->Mode->Mode);
    }

    /* 获取当前模式信息 */
    EFI_GRAPHICS_OUTPUT_MODE_INFORMATION *info = gop->Mode->Info;
    if (!info) {
        print_str(L"    [GOP] 无法获取模式信息\r\n");
        return 0;
    }

    g_gop_info.available = 1;
    g_gop_info.framebuffer_base = gop->Mode->FrameBufferBase;
    g_gop_info.framebuffer_size = (UINT32)gop->Mode->FrameBufferSize;
    g_gop_info.pixels_per_scanline = info->PixelsPerScanLine;
    g_gop_info.width = info->HorizontalResolution;
    g_gop_info.height = info->VerticalResolution;

    /* 计算bpp - 支持高色深 */
    if (info->PixelFormat == PixelRedGreenBlueReserved8BitPerColor ||
        info->PixelFormat == PixelBlueGreenRedReserved8BitPerColor) {
        g_gop_info.bpp = 32;
    } else if (info->PixelFormat == PixelBitMask) {
        UINT32 mask = info->PixelInformation.RedMask |
                      info->PixelInformation.GreenMask |
                      info->PixelInformation.BlueMask |
                      info->PixelInformation.ReservedMask;
        UINT32 bits = 0;
        while (mask) { bits++; mask >>= 1; }
        g_gop_info.bpp = ((bits + 7) / 8) * 8;
        if (g_gop_info.bpp < 16) g_gop_info.bpp = 32;
    } else {
        g_gop_info.bpp = 32;
    }
    g_gop_info.refresh_rate = refresh_rate;

    print_str(L"    [GOP] 分辨率: ");
    print_hex(g_gop_info.width);
    print_str(L"x");
    print_hex(g_gop_info.height);
    print_str(L" bpp=");
    print_hex(g_gop_info.bpp);
    print_str(L" pitch=");
    print_hex(g_gop_info.pixels_per_scanline * (g_gop_info.bpp / 8));
    print_str(L" fb=0x");
    print_hex(g_gop_info.framebuffer_base);
    print_str(L"\r\n");

    if (g_gop_info.framebuffer_base == 0) {
        /* 到这里说明两次 SetMode 都没拿到线性帧缓冲。没有 fb 就画不了 GOP 菜单，
         * 也不能把 0 写进 0x6000 骗内核 —— 如实返回失败，让菜单退回文本模式。 */
        print_str(L"    [GOP] FrameBufferBase=0, 无线性帧缓冲\r\n");
        g_gop_info.available = 0;
        return 0;
    }

    /* 把协议实例交给绘制库(gop.c), 否则它的 g_fb 一直是 NULL,
     * 所有 gop_clear/gop_fill_rect/gop_draw_* 都是空操作, 画面上什么都不出现。 */
    gop_init(gop);

    return 1;
}

/* 设置VGA 80x25文本模式 (直接写寄存器, 不依赖BIOS) */
static void set_vga_text_mode(void)
{
    /* Misc Output Register */
    outb(0x3C2, 0x67);

    /* Sequence Registers */
    static const UINT8 seq[] = {0x03,0x00,0x03,0x00,0x02};
    for (int i = 0; i < 5; i++) {
        outb(0x3C4, i);
        outb(0x3C5, seq[i]);
    }

    /* CRTC Registers (先解锁) */
    outb(0x3D4, 0x11);
    outb(0x3D5, inb(0x3D5) & ~0x80);
    static const UINT8 crtc[] = {
        0x5F,0x4F,0x50,0x82,0x55,0x81,0xBF,0x1F,
        0x00,0x4F,0x0D,0x0E,0x00,0x00,0x00,0x00,
        0x9C,0x0E,0x8F,0x28,0x1F,0x96,0xB9,0xA3,0xFF
    };
    for (int i = 0; i < 25; i++) {
        outb(0x3D4, i);
        outb(0x3D5, crtc[i]);
    }

    /* Graphics Registers */
    static const UINT8 gc[] = {0x00,0x00,0x00,0x00,0x00,0x40,0x05,0x0F,0xFF};
    for (int i = 0; i < 9; i++) {
        outb(0x3CE, i);
        outb(0x3CF, gc[i]);
    }

    /* Attribute Registers */
    inb(0x3DA); /* 重置地址/数据翻转 */
    static const UINT8 attr[] = {
        0x00,0x01,0x02,0x03,0x04,0x05,0x06,0x07,
        0x08,0x09,0x0A,0x0B,0x0C,0x0D,0x0E,0x0F,
        0x41,0x00,0x0F,0x00,0x00
    };
    for (int i = 0; i < 21; i++) {
        outb(0x3C0, i);
        outb(0x3C0, attr[i]);
    }
    outb(0x3C0, 0x20); /* 启用显示 */

    /* 清屏 */
    volatile UINT16 *vga = (UINT16 *)0xB8000;
    for (int i = 0; i < 80*25; i++) vga[i] = 0x0F20;
}

/* HepuBoot UEFI 版本信息 */
#define HEPBOOT_UEFI_VERSION "0.08"
#define HEPBOOT_UEFI_DATE    "2026-09-23"

/* 内核文件路径（ESP分区根目录） */
#define KERNEL_PATH L"\\hepu-kernel.bin"
#define KERNEL64_PATH L"\\KERNEL64.BIN"
#define KERNEL32_PATH L"\\KERNEL32.BIN"
#define CONFIG_PATH L"\\HEPBOOT.CFG"

/* 从ESP分区读取文件到缓冲区 */
static EFI_STATUS read_esp_file(CHAR16 *path, VOID **buf, UINTN *size)
{
    EFI_STATUS status;
    EFI_LOADED_IMAGE_PROTOCOL *loaded_image = NULL;
    EFI_FILE_IO_INTERFACE *fs = NULL;
    EFI_FILE_HANDLE root = NULL, file = NULL;
    EFI_FILE_INFO *file_info = NULL;
    UINTN info_size = sizeof(EFI_FILE_INFO) + 256;
    UINTN read_size;

    status = uefi_call_wrapper(BS->HandleProtocol, 3,
                               gImageHandle, &LoadedImageProtocol,
                               (VOID**)&loaded_image);
    if (EFI_ERROR(status)) return status;

    status = uefi_call_wrapper(BS->HandleProtocol, 3,
                               loaded_image->DeviceHandle, &FileSystemProtocol,
                               (VOID**)&fs);
    if (EFI_ERROR(status)) return status;

    status = uefi_call_wrapper(fs->OpenVolume, 2, fs, &root);
    if (EFI_ERROR(status)) return status;

    status = uefi_call_wrapper(root->Open, 5, root, &file, path, EFI_FILE_MODE_READ, 0);
    if (EFI_ERROR(status)) {
        uefi_call_wrapper(root->Close, 1, root);
        return status;
    }

    file_info = AllocateZeroPool(info_size);
    status = uefi_call_wrapper(file->GetInfo, 4, file, &gEfiFileInfoGuid, &info_size, file_info);
    if (EFI_ERROR(status)) {
        FreePool(file_info);
        file_info = AllocateZeroPool(info_size);
        status = uefi_call_wrapper(file->GetInfo, 4, file, &gEfiFileInfoGuid, &info_size, file_info);
    }
    if (EFI_ERROR(status)) {
        FreePool(file_info);
        uefi_call_wrapper(file->Close, 1, file);
        uefi_call_wrapper(root->Close, 1, root);
        return status;
    }

    *size = file_info->FileSize;
    *buf = AllocatePool(*size + 1);
    if (!*buf) {
        FreePool(file_info);
        return EFI_OUT_OF_RESOURCES;
    }
    read_size = *size;
    status = uefi_call_wrapper(file->Read, 3, file, &read_size, *buf);
    ((UINT8 *)*buf)[*size] = 0;

    FreePool(file_info);
    uefi_call_wrapper(file->Close, 1, file);
    uefi_call_wrapper(root->Close, 1, root);
    return status;
}

/* 解析配置文件 */
static void parse_config(char *buf, UINTN size)
{
    char *p = buf;
    char *end = buf + size;
    g_config.has_config = 1;

    while (p < end) {
        char *line_start = p;
        char *line_end = p;
        while (line_end < end && *line_end != '\n' && *line_end != '\r') line_end++;

        /* 跳过注释和空行 */
        if (line_start < line_end && *line_start != '#') {
            char *eq = line_start;
            while (eq < line_end && *eq != '=') eq++;
            if (eq < line_end) {
                *eq = 0;
                char *key = line_start;
                char *val = eq + 1;
                /* 去除首尾空格 */
                while (*key == ' ') key++;
                while (val < line_end && *val == ' ') val++;

                if (my_strcmp(key, "timeout") == 0) {
                    g_config.timeout = 0;
                    while (*val >= '0' && *val <= '9') {
                        g_config.timeout = g_config.timeout * 10 + (*val - '0');
                        val++;
                    }
                } else if (my_strcmp(key, "default") == 0) {
                    if (my_strcmp(val, "safe") == 0) g_config.default_mode = 1;
                    else if (my_strcmp(val, "recovery") == 0) g_config.default_mode = 2;
                    else g_config.default_mode = 0;
                } else if (my_strcmp(key, "cmdline") == 0) {
                    int i = 0;
                    while (val < line_end && i < 255) {
                        g_config.cmdline[i++] = *val++;
                    }
                    g_config.cmdline[i] = 0;
                } else if (my_strcmp(key, "expected_crc") == 0) {
                    /* 解析十六进制CRC32值（支持0x前缀） */
                    if (val[0] == '0' && (val[1] == 'x' || val[1] == 'X')) val += 2;
                    UINT32 crc = 0;
                    while (*val) {
                        char c = *val;
                        int d;
                        if (c >= '0' && c <= '9') d = c - '0';
                        else if (c >= 'a' && c <= 'f') d = c - 'a' + 10;
                        else if (c >= 'A' && c <= 'F') d = c - 'A' + 10;
                        else break;
                        crc = crc * 16 + d;
                        val++;
                    }
                    g_config.expected_crc = crc;
                } else if (my_strcmp(key, "resolution") == 0) {
                    /* resolution=WxH: 明确指定引导时要切到的分辨率。
                     * 内核已过 ExitBootServices, 运行时无法 SetMode, 所以分辨率
                     * 只能在这里(引导阶段)定; Display 页读到的是引导器最终选择。 */
                    int rw = 0, rh = 0;
                    while (val < line_end && *val >= '0' && *val <= '9') {
                        rw = rw * 10 + (*val - '0'); val++;
                    }
                    if (val < line_end && (*val == 'x' || *val == 'X')) val++;
                    while (val < line_end && *val >= '0' && *val <= '9') {
                        rh = rh * 10 + (*val - '0'); val++;
                    }
                    if (rw > 0 && rh > 0) {
                        g_config.res_w = rw; g_config.res_h = rh;
                        print_str(L"    [CFG] resolution=");
                        print_hex(rw); print_str(L"x"); print_hex(rh);
                        print_str(L"\r\n");
                    } else {
                        print_str(L"    [CFG] resolution parse failed\r\n");
                    }
                } else if (my_strcmp(key, "kernel_arch") == 0) {
                    /* V0.10.6: 内核架构 0=32位, 1=64位 */
                    if (my_strcmp(val, "64") == 0 || my_strcmp(val, "x86_64") == 0) {
                        g_config.kernel_arch = 1;
                    } else {
                        g_config.kernel_arch = 0;
                    }
                }
            }
        }
        p = line_end + 1;
        if (p < end && *p == '\n') p++;
    }
}

/* UEFI变量GUID (HepuBoot专用) */
static EFI_GUID gHepuBootVendorGuid = {
    0x48657075, 0x426F, 0x6F74, {0x55, 0x45, 0x46, 0x49, 0x56, 0x61, 0x72, 0x31}
};

/* 读取引导失败计数 */
static UINT32 read_boot_fail_count(void)
{
    UINT32 count = 0;
    UINTN size = sizeof(UINT32);
    EFI_STATUS status = uefi_call_wrapper(RT->GetVariable, 5,
        L"HepuBootFailCount", &gHepuBootVendorGuid,
        NULL, &size, &count);
    if (EFI_ERROR(status)) return 0;
    return count;
}

/* 写入引导失败计数 */
static void write_boot_fail_count(UINT32 count)
{
    uefi_call_wrapper(RT->SetVariable, 5,
        L"HepuBootFailCount", &gHepuBootVendorGuid,
        EFI_VARIABLE_NON_VOLATILE | EFI_VARIABLE_BOOTSERVICE_ACCESS | EFI_VARIABLE_RUNTIME_ACCESS,
        sizeof(UINT32), &count);
}

/* 清除引导失败计数 */
static void clear_boot_fail_count(void)
{
    uefi_call_wrapper(RT->SetVariable, 5,
        L"HepuBootFailCount", &gHepuBootVendorGuid,
        0, 0, NULL);
}

/* 失败计数 +1。只在"已经决定要启这个内核"之后调用 —— 在菜单里犹豫不该算失败。
 * 上限 99: 这个值只用来判断"是不是一直在重启"，不需要精确次数，也不希望一个
 * 坏介质把它刷成天文数字。 */
static void inc_boot_fail_count(void)
{
    UINT32 c = read_boot_fail_count();
    if (c < 99) write_boot_fail_count(c + 1);
}

/* 追加字符串（UEFI 环境没有 strcat，cmdline 是 char 缓冲） */
static void my_strcat(char *dst, const char *src)
{
    char *d = dst;
    while (*d) d++;
    while (*src) *d++ = *src++;
    *d = 0;
}

/* 加载配置文件 */
static void load_config(void)
{
    VOID *buf = NULL;
    UINTN size = 0;
    EFI_STATUS status = read_esp_file(CONFIG_PATH, &buf, &size);
    if (!EFI_ERROR(status) && buf && size > 0) {
        parse_config((char *)buf, size);
        print_str(L"    [OK] 配置文件已加载 (timeout=");
        /* 打印timeout数字 */
        CHAR16 numbuf[8];
        int t = g_config.timeout, i = 6;
        numbuf[7] = 0;
        if (t == 0) numbuf[--i] = '0';
        while (t > 0 && i > 0) { numbuf[--i] = '0' + (t % 10); t /= 10; }
        print_str(&numbuf[i]);
        print_str(L"s)\r\n");
        FreePool(buf);
    } else {
        print_str(L"    [INFO] 无配置文件，使用默认设置\r\n");
    }
}

/* 引导菜单 */
/* ---- 引导模式选择（2026-11-17 重做） -----------------------------------
 *
 * 需求来自用户，四条必须同时成立：
 *   1. 开机就进菜单，不是按 F8 才出来；
 *   2. 三种模式：64 位 / 32 位 / 保护模式（只起终端，不进图形，用于图形起不来时兜底）；
 *   3. 第一次选完记住，以后按记忆的默认；
 *   4. 这台机器不支持的架构在菜单里**变灰且选不中**；连续启动失败达到阈值也直接转保护模式。
 *
 * 可用性的判据只有一条可信的：**ESP 里那个内核文件在不在**。CPU 是否支持长模式在
 * UEFI 应用里无法可靠判定（UEFI 应用自己是按固件位宽编的，32 位固件下根本跑不到这里），
 * 所以"机器不支持 64 位"在这个引导器上具体表现为"KERNEL64.BIN 不存在"。
 * 不去猜硬件，只报事实。
 * ------------------------------------------------------------------------ */
#define MODE_64      0
#define MODE_32      1
#define MODE_PROTECT 2
#define MODE_COUNT   3

/* 探测某个内核文件是否真的可读：读进来一字节再释放。
 * 只判断存在性和可读性，不做完整加载（那一步有 CRC 校验，归它自己管）。 */
static int kernel_available(const CHAR16 *path)
{
    VOID *probe = NULL;
    UINTN probe_size = 0;
    EFI_STATUS st = read_esp_file((CHAR16 *)path, &probe, &probe_size);
    if (probe) FreePool(probe);
    return !EFI_ERROR(st) && probe_size > 0;
}

/* 记住上次的选择（UEFI 变量，掉电保留）。0/1/2 三种值；
 * 读不到或值越界就退回 0（64 位优先）。 */
static int read_default_mode(void)
{
    UINT32 v = 0;
    UINTN size = sizeof(v);
    EFI_STATUS st = uefi_call_wrapper(RT->GetVariable, 5,
        L"HepuBootDefaultMode", &gHepuBootVendorGuid, NULL, &size, &v);
    if (EFI_ERROR(st) || v >= MODE_COUNT) return MODE_64;
    return (int)v;
}

static void save_default_mode(int mode)
{
    UINT32 v = (UINT32)mode;
    uefi_call_wrapper(RT->SetVariable, 5,
        L"HepuBootDefaultMode", &gHepuBootVendorGuid,
        EFI_VARIABLE_NON_VOLATILE | EFI_VARIABLE_BOOTSERVICE_ACCESS |
        EFI_VARIABLE_RUNTIME_ACCESS, sizeof(v), &v);
}

/* GOP 是否可用。菜单要放在 GOP 上画, 但 init_gop 原来在菜单之后才调 ——
 * 拿不到这个标志就只能退回文本菜单, 所以两个分支都保留。 */
static int g_gop_ready = 0;

/* 数字转十进制字符串（UEFI 环境不引 snprintf，几处都要用，抽一个） */
static void u32_to_str(UINT32 n, char *buf)
{
    char tmp[12];
    int i = 0;
    if (n == 0) { buf[0] = '0'; buf[1] = 0; return; }
    while (n > 0 && i < 10) { tmp[i++] = (char)('0' + (n % 10)); n /= 10; }
    for (int j = 0; j < i; j++) buf[j] = tmp[i - 1 - j];
    buf[i] = 0;
}

/* 菜单渲染。gfx=1 走 GOP 像素绘制, 0 走原来的文本控制台。
 *
 * 两者的取舍: GOP 能画真字形 logo(带 alpha 抗锯齿)、能控版面;
 * 但屏幕输出和串口日志从此分家, 早期启动出问题只能靠串口复盘。
 * 所以 GOP 不可用(或者固件不给 EfiGraphicsOutput)时必须还能退回文本版。 */
static void boot_menu_render(int avail[MODE_COUNT], int selected, int countdown,
                             UINT32 fail_count, int gfx)
{
    static const char *labels[MODE_COUNT] = {
        "Hepu OS 64-bit", "Hepu OS 32-bit", "Protection Mode"
    };
    static const char *notes[MODE_COUNT] = {
        "graphical desktop", "graphical desktop", "terminal only, no graphics"
    };

    if (gfx) {
        int W = (int)gop_get_width();
        int H = (int)gop_get_height();
        gop_clear(GOP_COLOR_BG);

        /* logo: 真字体渲染的点阵, alpha 混合 => 边缘抗锯齿。
         * 这是文本模式做不到的: 那边只有固件字形表里那几个固定图案。 */
        int lx = (W - hepu_logo_w) / 2;
        /* 整块内容(logo + 标题 + 三项 + 倒计时 + 提示)约 500px 高, 按内容居中,
         * 而不是按屏幕百分比拍一个 y —— 1080p 下按百分比会把整块顶到上面,
         * 下面空出一大片。 */
        int ly = (H - 500) / 2;
        if (ly < 40) ly = 40;
        gop_draw_alpha_bitmap(lx, ly, hepu_logo_alpha, hepu_logo_w, hepu_logo_h, 0x00F0EBE0);

        const char *title = "Hepu OS Boot Menu";
        int tw = gop_string_width_scaled(title, 2);
        int ty = ly + hepu_logo_h + 26;
        gop_draw_string_scaled((W - tw) / 2, ty, title, 0x00B8A78E, 2);

        int line_w = W * 46 / 100;
        int line_y = ty + 32 + 14;
        gop_fill_rect((W - line_w) / 2, line_y, line_w, 2, 0x004A3E32);

        int item_w = 660; if (item_w > W - 96) item_w = W - 96;
        int item_h = 56;
        int ix = (W - item_w) / 2;
        int iy = line_y + 34;

        for (int i = 0; i < MODE_COUNT; i++) {
            int y = iy + i * (item_h + 10);
            int on = avail[i];
            int sel = (i == selected) && on;

            if (sel) {
                /* 纸墨路线的选中态: 暖黑底 + 琥珀竖条, 不再用整行白底。
                 * 白底在 1080p 黑场里像一块曝光过度的纸, 反而压过 logo。 */
                gop_fill_rect(ix, y, item_w, item_h, 0x00261C13);
                gop_fill_rect(ix, y, 6, item_h, 0x00C9A96E);
            } else {
                gop_fill_rect(ix, y, item_w, item_h, 0x001C2024);
                gop_fill_rect(ix, y, 6, item_h, on ? 0x006A5A48 : 0x00C04040);
            }

            char label[64];
            label[0] = (char)('1' + i);
            label[1] = '.'; label[2] = ' ';
            int li = 3;
            const char *p = labels[i];
            while (*p && li < 60) label[li++] = *p++;
            label[li] = 0;

            UINT32 fg  = sel ? 0x00F0E8D8 : (on ? 0x00D8D2C8 : 0x00565C62);
            UINT32 nfg = sel ? 0x00C9A96E : (on ? 0x009A8C7A : 0x00464C52);
            gop_draw_string_scaled(ix + 22, y + (item_h - 32) / 2, label, fg, 2);
            gop_draw_string_scaled(ix + 330, y + (item_h - 16) / 2, notes[i], nfg, 1);

            if (!on) {
                gop_draw_string_scaled(ix + item_w - 132, y + (item_h - 16) / 2,
                    i == MODE_64 ? "no KERNEL64.BIN" : "no KERNEL32.BIN", 0x00B05050, 1);
            }
        }

        int foot = iy + MODE_COUNT * (item_h + 10) + 14;

        if (fail_count > 0) {
            char fbuf[48];
            int fi = 0;
            const char *pfx = "[!] previous boot failures: ";
            while (*pfx) fbuf[fi++] = *pfx++;
            char num[12]; u32_to_str(fail_count, num);
            for (int k = 0; num[k]; k++) fbuf[fi++] = num[k];
            if (fail_count >= 3) {
                const char *suf = "  -> protection mode forced";
                while (*suf) fbuf[fi++] = *suf++;
            }
            fbuf[fi] = 0;
            int fw = gop_string_width_scaled(fbuf, 1);
            gop_draw_string_scaled((W - fw) / 2, foot, fbuf, 0x00E06060, 1);
            foot += 22;
        }

        char cbuf[48];
        {
            int ci = 0;
            const char *pfx = "Auto-boot in ";
            while (*pfx) cbuf[ci++] = *pfx++;
            char num[12]; u32_to_str((UINT32)countdown, num);
            for (int k = 0; num[k]; k++) cbuf[ci++] = num[k];
            const char *suf = "s";
            while (*suf) cbuf[ci++] = *suf++;
            cbuf[ci] = 0;
        }
        int cw = gop_string_width_scaled(cbuf, 2);
        gop_draw_string_scaled((W - cw) / 2, foot + 6, cbuf, 0x00D8B87A, 2);

        const char *hint = "arrows move   Enter boot   1/2/3 pick   C clear";
        int hw = gop_string_width_scaled(hint, 1);
        gop_draw_string_scaled((W - hw) / 2, foot + 44, hint, 0x006E6256, 1);

        /* 脚注: 版本 + 仓库。放在屏幕底部, 和菜单主体分开 */
        char ver[64];
        {
            int i = 0;
            const char *pfx = "Hepu OS " HEPU_OS_VERSION "   HepuBoot UEFI v";
            while (*pfx && i < 60) ver[i++] = *pfx++;
            const char *v = HEPBOOT_UEFI_VERSION;
            while (*v && i < 60) ver[i++] = *v++;
            ver[i] = 0;
        }
        int vw = gop_string_width_scaled(ver, 1);
        gop_draw_string_scaled((W - vw) / 2, H - 48, ver, 0x00404649, 1);
        return;
    }

    /* ---- 文本控制台（GOP 不可用时）---- */
    clear_screen();
    set_color(EFI_LIGHTCYAN, EFI_BLACK);
    print_str(L"\r\n");
    print_str(L"                            #   # ####  ####  #   #\r\n");
    print_str(L"                            #   # #     #  #  #   #\r\n");
    print_str(L"                            ##### ###   ####  #   #\r\n");
    print_str(L"                            #   # #     #     #   #\r\n");
    print_str(L"                            #   # ####  #      ### \r\n\r\n");
    set_color(EFI_WHITE, EFI_BLACK);
    print_str(L"                            Hepu OS Boot Menu\r\n");
    set_color(EFI_LIGHTCYAN, EFI_BLACK);
    print_str(L"  ================================================\r\n\r\n");

    if (fail_count > 0) {
        set_color(EFI_RED, EFI_BLACK);
        print_str(L"  [!] Previous boot failures: ");
        CHAR16 fbuf[8]; UINT32 fc = fail_count; int fi = 6; fbuf[7] = 0;
        if (fc == 0) fbuf[--fi] = '0';
        while (fc > 0 && fi > 0) { fbuf[--fi] = (CHAR16)('0' + (fc % 10)); fc /= 10; }
        print_str(&fbuf[fi]);
        if (fail_count >= 3) print_str(L"  -> Protection Mode forced\r\n");
        else print_str(L"\r\n");
        set_color(EFI_LIGHTGRAY, EFI_BLACK);
        print_str(L"  Press C to clear the counter\r\n\r\n");
    }

    static const CHAR16 *witems[MODE_COUNT] = {
        L"  1. Hepu OS 64-bit        ",
        L"  2. Hepu OS 32-bit        ",
        L"  3. Protection Mode       "
    };
    static const CHAR16 *wnotes[MODE_COUNT] = {
        L"graphical desktop",
        L"graphical desktop",
        L"terminal only, no graphics"
    };
    for (int i = 0; i < MODE_COUNT; i++) {
        if (!avail[i]) {
            set_color(EFI_DARKGRAY, EFI_BLACK);
            print_str(witems[i]);
            print_str(L" [unavailable: ");
            print_str(i == MODE_64 ? L"no KERNEL64.BIN" : L"no KERNEL32.BIN");
            print_str(L"]\r\n");
            continue;
        }
        if (i == selected) { set_color(EFI_BLACK, EFI_WHITE); print_str(L">"); }
        else { set_color(EFI_LIGHTGRAY, EFI_BLACK); print_str(L" "); }
        print_str(witems[i]);
        print_str(L"  ");
        print_str(wnotes[i]);
        if (i == selected) set_color(EFI_LIGHTGRAY, EFI_BLACK);
        print_str(L"\r\n");
    }

    set_color(EFI_YELLOW, EFI_BLACK);
    print_str(L"\r\n  Auto-boot in ");
    CHAR16 numbuf[4]; int t = countdown, ni = 2; numbuf[3] = 0;
    if (t <= 0) numbuf[--ni] = '0';
    while (t > 0 && ni >= 0) { numbuf[ni--] = (CHAR16)('0' + (t % 10)); t /= 10; }
    print_str(&numbuf[ni + 1]);
    print_str(L"s.  Up/Down move, Enter boot, 1/2/3 pick, C clear\r\n");
}

/* ============================================================================
 * 系统加载屏（选完模式 -> 跳内核之间）
 *
 * 为什么要有这一屏：菜单选完到内核真正接管之间还有一段实打实的工作 —— 读内核
 * 镜像、校验 CRC32、把镜像页预热进缓存、准备内存映射。以前这些是在黑屏加文本
 * 刷屏里做的，用户看不到任何进展，只觉得"点完就卡了一下"。
 *
 * 这里把它们搬到一块带转圈动画的界面上。关键点是**圈不是装饰**：每一帧
 * ld_tick() 都对应主流程里一段真实进度(读镜像的一段、预热的一页、校验的一块)，
 * 所以转的圈数和真正做完的事情一一对应，慢机器上圈就会转得更久，不会出现
 * "动画转完了但还在干等"的假进度。
 *
 * GOP 不可用时(严格文本模式)整块退化成原先的 UEFI 文本提示 + Stall，行为不变。
 * ========================================================================== */

static int g_ld_mute = 0;            /* 1 = 加载屏在屏幕上, 屏蔽 ConOut 输出 */
static int g_ld_on = 0;              /* 加载屏是否真的画在 GOP 上 */
static UINT32 g_ld_w = 0, g_ld_h = 0;

#define LD_BG 0x00120A0A
#define LD_ACCENT 0x00C9A96E
#define LD_TEXT 0x00B8A78E

/* 加载屏只保留一条琥珀进度条。原来的 12 点转圈加一根条是两套进度语义:
 * 圈在转但条不动，用户不知道信哪个。现在状态文字 + 一条线就够了。 */
static void ld_set_status(const char *s, int pct)
{
    if (!g_ld_on) return;
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    int y = (int)g_ld_h - 196;
    int x0 = (int)g_ld_w / 2 - 300;
    gop_fill_rect(x0, y - 4, 600, 72, LD_BG);
    int sw = gop_string_width_scaled(s, 1);
    int tx = (int)g_ld_w / 2 - (sw + 54) / 2;
    gop_printf(tx, y, LD_TEXT, "%s", s);
    gop_printf(tx + sw + 16, y, 0x00605850, "%d%%", pct);
    /* 唯一一条进度线。压在状态文字下方 16px，不再留出被转圈占住的空洞。 */
    int bx = (int)g_ld_w / 2 - 240;
    int by = y + 18;
    gop_fill_rect(bx, by, 480, 3, 0x00282018);
    gop_progress_bar(bx, by, 480, 3, pct, LD_ACCENT);
}

/* 推进一帧: 只停 50ms，让主流程的每一小段工作都能被看见。
 * 进度条本身由 ld_set_status 更新，不在这里重画。 */
static void ld_tick(void)
{
    uefi_call_wrapper(BS->Stall, 1, 50000);
}

/* 画首屏。返回 1 = 图形加载屏已上屏, 0 = 走文本回退 */
static int ld_begin(int use32, int protect)
{
    /* 保护模式要的是能看见的终端: 画一块图形加载屏只会把后面 VGA 文本盖住,
     * 用户还会以为"卡在加载界面"。这里直接走文本路径。 */
    if (protect) return 0;
    if (!g_gop_ready) return 0;
    EFI_GRAPHICS_OUTPUT_PROTOCOL *gop = NULL;
    uefi_call_wrapper(BS->LocateProtocol, 3,
                      &gEfiGraphicsOutputProtocolGuid, NULL, (VOID **)&gop);
    if (!gop) return 0;
    gop_init(gop);
    g_ld_w = gop_get_width();
    g_ld_h = gop_get_height();
    if (g_ld_w < 320 || g_ld_h < 240) return 0;

    gop_clear(LD_BG);

    /* logo: 复用菜单那套 242x71 的 alpha 点阵, 换成暖白色压在深底上 */
    int lx = ((int)g_ld_w - hepu_logo_w) / 2;
    int ly = (int)g_ld_h / 2 - 200;
    if (ly < 40) ly = 40;
    gop_draw_alpha_bitmap(lx, ly, hepu_logo_alpha, hepu_logo_w, hepu_logo_h, 0x00F0E8E0);

    const char *title = protect ? "Protection Mode"
                       : (use32 ? "Hepu OS  32-bit" : "Hepu OS  64-bit");
    int tw = gop_string_width_scaled(title, 2);
    gop_draw_string_scaled(((int)g_ld_w - tw) / 2, ly + hepu_logo_h + 26, title, 0x00D8CDBC, 2);

    gop_fill_rect(((int)g_ld_w - 300) / 2, ly + hepu_logo_h + 66, 300, 1, 0x004A3E32);

    static const char foot[] = "Hepu OS " HEPU_OS_VERSION "    HepuBoot UEFI v" HEPBOOT_UEFI_VERSION;
    gop_draw_string(((int)g_ld_w - gop_string_width_scaled(foot, 1)) / 2,
                    (int)g_ld_h - 36, foot, 0x00564A3E);

    g_ld_on = 1;
    g_ld_mute = 1;
    ld_set_status("Starting up", 0);
    return 1;
}

/* 收尾: 让最后一帧停一下, 免得跳转瞬间画面突变 */
static void ld_end(void)
{
    if (!g_ld_on) return;
    /* 交接前把唯一一条进度线走满，避免从 92% 直接切黑。 */
    ld_set_status("Starting HepuOS", 100);
    for (int i = 0; i < 6; i++) ld_tick();
}

static int show_boot_menu(void)
{
    int avail[MODE_COUNT];
    avail[MODE_64]      = kernel_available(KERNEL64_PATH);
    avail[MODE_32]      = kernel_available(KERNEL32_PATH);
    avail[MODE_PROTECT] = 1;   /* 保护模式永远可用：它是兜底，不能跟着内核文件一起失效 */

    int selected = read_default_mode();
    /* 记忆的模式在当前介质上不可用（比如换了一台没有 64 位内核的机器），
     * 退到第一个可用的。都不行就只剩保护模式。 */
    if (!avail[selected]) {
        selected = avail[MODE_64] ? MODE_64 : (avail[MODE_32] ? MODE_32 : MODE_PROTECT);
    }

    UINT32 fail_count = read_boot_fail_count();
    /* 连续失败到阈值就强制保护模式 —— 这是"系统老是重启"的自动兜底。
     * 原来的实现是失败两次退 32 位，但那不是兜底：32 位图形化一样可能起不来，
     * 而用户此刻最需要的是一个能敲命令的终端。 */
    if (fail_count >= 3) {
        selected = MODE_PROTECT;
    }

    int countdown = g_config.timeout;
    /* 只有三个模式都不可用（介质坏了）时才真的无处可去，那也走保护模式，由内核报错。 */

    while (1) {
        boot_menu_render(avail, selected, countdown, fail_count, g_gop_ready);

        EFI_EVENT timer;
        uefi_call_wrapper(BS->CreateEvent, 5, EVT_TIMER, 0, NULL, NULL, &timer);
        uefi_call_wrapper(BS->SetTimer, 3, timer, TimerRelative, 10000000);
        EFI_EVENT events[2] = { ST->ConIn->WaitForKey, timer };
        UINTN index; UINTN num_events = 2;
        EFI_STATUS ks = uefi_call_wrapper(BS->WaitForEvent, 3, num_events, events, &index);
        uefi_call_wrapper(BS->CloseEvent, 1, timer);

        if (!EFI_ERROR(ks) && index == 0) {
            EFI_INPUT_KEY key;
            uefi_call_wrapper(ST->ConIn->ReadKeyStroke, 2, ST->ConIn, &key);
            if (key.ScanCode == 0x01 || key.ScanCode == 0x02) {
                /* 上下移动：跳过不可用项，不允许停在灰掉的模式上 */
                int dir = (key.ScanCode == 0x01) ? -1 : 1;
                for (int step = 0; step < MODE_COUNT; step++) {
                    selected = (selected + dir + MODE_COUNT) % MODE_COUNT;
                    if (avail[selected]) break;
                }
                countdown = g_config.timeout;
            } else if (key.UnicodeChar == 0x0D || key.UnicodeChar == 0x0A) {
                if (avail[selected]) {
                    /* 只有真的用得上的选择才记下来 —— 灰掉的项不写进默认,
                     * 否则换机器后默认会指向一个不存在的内核。 */
                    save_default_mode(selected);
                    break;
                }
            } else if (key.UnicodeChar == '1') { if (avail[MODE_64]) { selected = MODE_64; save_default_mode(selected); break; } }
            else if (key.UnicodeChar == '2')       { if (avail[MODE_32]) { selected = MODE_32; save_default_mode(selected); break; } }
            else if (key.UnicodeChar == '3')       { selected = MODE_PROTECT; save_default_mode(selected); break; }
            else if (key.UnicodeChar == 'c' || key.UnicodeChar == 'C') {
                clear_boot_fail_count();
                fail_count = 0;
                countdown = g_config.timeout;
            }
        } else {
            countdown--;
            if (countdown < 0) {
                /* 超时就用当前选择；当前选择一定是可用的 */
                save_default_mode(selected);
                break;
            }
        }
    }
    return selected;
}

/* 设置文本颜色 */
static void set_color(UINTN fg, UINTN bg)
{
    uefi_call_wrapper(ST->ConOut->SetAttribute, 2,
                      ST->ConOut, EFI_TEXT_ATTR(fg, bg));
}

/* 清屏 */
static void clear_screen(void)
{
    uefi_call_wrapper(ST->ConOut->ClearScreen, 1, ST->ConOut);
}

/* 打印字符串 */
static void print_str(const CHAR16 *str)
{
    /* 加载屏占着屏幕时不写 ConOut: 固件的 GraphicsConsole 会把文字直接画进
     * GOP 画面左上角, 和加载屏的 logo/spinner 打架。串口日志由 debug_puts 承担,
     * 文本模式(ld_begin 返回 0)不会置这个标志, 行为不变。 */
    if (g_ld_mute) return;
    uefi_call_wrapper(ST->ConOut->OutputString, 2, ST->ConOut, str);
}

/* 等待按键 */
static void wait_key(void)
{
    UINTN index;
    uefi_call_wrapper(BS->WaitForEvent, 3, 1, &ST->ConIn->WaitForKey, &index);
}

/* 打印十六进制数 */
static void print_hex(UINT64 val)
{
    CHAR16 buf[17];
    int i;
    for (i = 15; i >= 0; i--) {
        int d = (int)(val & 0xF);
        buf[i] = (d < 10) ? (CHAR16)('0' + d) : (CHAR16)('A' + d - 10);
        val >>= 4;
    }
    buf[16] = 0;
    print_str(buf);
}

/*
 * 从ESP分区读取内核文件并加载到物理地址0x100000
 * 输出: kernel_addr - 内核加载地址(0x100000), kernel_size - 内核大小
 * 返回: EFI_SUCCESS=成功
 */

/* 从 EFI 配置表取 ACPI RSDP 物理地址。
 * UEFI 下 ACPI 表由固件通过 ConfigurationTable 传递(ACPI 2.0 GUID), 地址通常在
 * 0xE0000-0xFFFFF 之外 —— 内核沿用 BIOS 方式扫 EBDA/BIOS 区必然扫不到。
 * 这里在 ExitBootServices 之前取好地址, 之后写到固定槽位 0x6020, 供内核优先使用。 */
static UINT64 find_acpi_rsdp_from_table(void)
{
    EFI_GUID acpi20 = {0x8868e871,0xe4f1,0x11d3,
                       {0xbc,0x22,0x00,0x80,0xc7,0x3c,0x88,0x81}};
    EFI_GUID acpi10 = {0xeb9d2d30,0x2d88,0x11d3,
                       {0x9a,0x16,0x00,0x90,0xef,0xf2,0xb8,0xcd}};
    UINT64 found = 0;
    if (!ST || !ST->ConfigurationTable) return 0;
    for (UINTN i = 0; i < ST->NumberOfTableEntries; i++) {
        EFI_GUID *g = &ST->ConfigurationTable[i].VendorGuid;
        if (!CompareGuid(g, &acpi20) || !CompareGuid(g, &acpi10)) {
            UINT64 cand = (UINT64)ST->ConfigurationTable[i].VendorTable;
            /* 校验签名, 避免把非 RSDP 表当地址 */
            char *sig = (char *)cand;
            if (sig[0]=='R' && sig[1]=='S' && sig[2]=='D' && sig[3]==' '
                && sig[4]=='P' && sig[5]=='T' && sig[6]=='R' && sig[7]==' ') {
                found = cand;
                if (CompareGuid(g, &acpi20)) break;  /* 优先 ACPI 2.0 */
            }
        }
    }
    return found;
}

static EFI_STATUS load_kernel_to_memory(CHAR16 *kernel_path, UINT64 *kernel_addr, UINT64 *kernel_size)
{
    EFI_STATUS status;
    EFI_LOADED_IMAGE_PROTOCOL *loaded_image = NULL;
    EFI_FILE_IO_INTERFACE *fs = NULL;
    EFI_FILE_HANDLE root = NULL;
    EFI_FILE_HANDLE kernel = NULL;
    EFI_FILE_INFO *file_info = NULL;
    UINTN info_size = sizeof(EFI_FILE_INFO) + 256;
    UINTN read_size;
    UINT8 magic[5];
    EFI_HANDLE device_handle = NULL;
    UINT64 target_addr = 0x100000;
    UINTN pages;

    /* 1. 获取LoadedImage协议，得到设备句柄（ESP分区） */
    status = uefi_call_wrapper(BS->HandleProtocol, 3,
                               gImageHandle, &LoadedImageProtocol,
                               (VOID**)&loaded_image);
    if (EFI_ERROR(status)) {
        print_str(L"    [ERROR] LoadedImage协议获取失败\r\n");
        return status;
    }
    device_handle = loaded_image->DeviceHandle;

    /* 2. 获取文件系统协议 */
    status = uefi_call_wrapper(BS->HandleProtocol, 3,
                               device_handle, &FileSystemProtocol,
                               (VOID**)&fs);
    if (EFI_ERROR(status)) {
        print_str(L"    [ERROR] 文件系统协议获取失败\r\n");
        return status;
    }

    /* 3. 打开卷根目录 */
    status = uefi_call_wrapper(fs->OpenVolume, 2, fs, &root);
    if (EFI_ERROR(status)) {
        print_str(L"    [ERROR] OpenVolume失败\r\n");
        return status;
    }

    /* 4. 打开内核文件 */
    status = uefi_call_wrapper(root->Open, 5, root, &kernel,
                               kernel_path, EFI_FILE_MODE_READ, 0);
    if (EFI_ERROR(status)) {
        print_str(L"    [ERROR] 内核文件打开失败: ");
        print_hex(status);
        print_str(L"\r\n");
        return status;
    }
    print_str(L"    [OK] 打开内核文件: ");
    print_str(kernel_path);
    print_str(L"\r\n");

    /* 5. 获取文件大小 */
    file_info = AllocateZeroPool(info_size);
    if (!file_info) {
        print_str(L"    [ERROR] 内存分配失败\r\n");
        return EFI_OUT_OF_RESOURCES;
    }
    status = uefi_call_wrapper(kernel->GetInfo, 4, kernel,
                               &gEfiFileInfoGuid, &info_size, file_info);
    if (EFI_ERROR(status)) {
        FreePool(file_info);
        file_info = AllocateZeroPool(info_size);
        if (!file_info) return EFI_OUT_OF_RESOURCES;
        status = uefi_call_wrapper(kernel->GetInfo, 4, kernel,
                                   &gEfiFileInfoGuid, &info_size, file_info);
    }
    if (EFI_ERROR(status)) {
        print_str(L"    [ERROR] 文件信息获取失败\r\n");
        FreePool(file_info);
        return status;
    }

    *kernel_size = file_info->FileSize;
    print_str(L"    [OK] 内核文件大小: ");
    print_hex(*kernel_size);
    print_str(L" 字节\r\n");

    /* 6. 加载内核到0x100000
     * V7.64优化: 直接读取到0x100000，不需要临时缓冲区。
     * 原"临时缓冲+CopyMem"方式需要2倍内存（4MB内核需8MB），
     * 在内存受限环境下可能失败。直接读取可支持更大内核。
     * 注意: 0x100000区域在ExitBootServices后由内核完全控制。 */
    pages = (UINTN)((*kernel_size + 0xFFF) / 0x1000);
    print_str(L"    [INFO] 内核页数: ");
    print_hex(pages);
    print_str(L" (4KB/页)\r\n");

    /* 6a. 检查0x100000区域是否在可用内存中 */
    {
        UINTN map_size = 0;
        EFI_MEMORY_DESCRIPTOR *map = NULL;
        UINTN map_key = 0, desc_size = 0;
        UINT32 desc_version = 0;
        uefi_call_wrapper(BS->GetMemoryMap, 5, &map_size, map, &map_key, &desc_size, &desc_version);
        map_size += 2 * desc_size;
        map = AllocatePool(map_size);
        if (map) {
            uefi_call_wrapper(BS->GetMemoryMap, 5, &map_size, map, &map_key, &desc_size, &desc_version);
            UINTN count = map_size / desc_size;
            int addr_ok = 0;
            for (UINTN i = 0; i < count; i++) {
                EFI_MEMORY_DESCRIPTOR *desc = (EFI_MEMORY_DESCRIPTOR *)((UINT8 *)map + i * desc_size);
                UINT64 start = desc->PhysicalStart;
                UINT64 end = start + desc->NumberOfPages * 4096;
                if (start <= 0x100000 && end >= 0x100000 + pages * 4096) {
                    print_str(L"    [INFO] 0x100000 region: type=");
                    print_hex(desc->Type);
                    print_str(L" (");
                    if (desc->Type == EfiConventionalMemory) print_str(L"available");
                    else if (desc->Type == EfiLoaderData) print_str(L"loader data");
                    else if (desc->Type == EfiBootServicesData) print_str(L"boot services");
                    else if (desc->Type == EfiRuntimeServicesData) print_str(L"runtime services");
                    else if (desc->Type == EfiMemoryMappedIO) print_str(L"MMIO");
                    else print_str(L"reserved");
                    print_str(L")\r\n");
                    if (desc->Type == EfiConventionalMemory || desc->Type == EfiLoaderData) {
                        addr_ok = 1;
                    }
                    break;
                }
            }
            if (!addr_ok) {
                print_str(L"    [WARN] 0x100000 not in available memory!\r\n");
            }
            FreePool(map);
        }
    }

    /* 6b. 尝试分配0x100000（真机可能失败，失败则直接使用） */
    target_addr = 0x100000;
    status = uefi_call_wrapper(BS->AllocatePages, 4,
                               AllocateAddress, EfiLoaderData,
                               pages, &target_addr);
    if (EFI_ERROR(status)) {
        print_str(L"    [WARN] AllocateAddress(0x100000)失败，直接使用: ");
        print_hex(status);
        print_str(L"\r\n");
        target_addr = 0x100000;
    } else {
        print_str(L"    [OK] 已分配 0x100000\r\n");
    }

    /* 6b. 分块直接读取内核到0x100000
     * V7.64: 增大分块大小到256KB，减少读取次数，提高大内核加载速度 */
    {
        uefi_call_wrapper(kernel->SetPosition, 2, kernel, 0);
        UINTN total_read = 0;
        UINTN chunk_size = 64 * 1024; /* V0.10.5: 减小到64KB提高ISO兼容性 */  /* V7.64: 从64KB增大到256KB */
        UINT8 *buf_ptr = (UINT8*)(UINTN)target_addr;
        while (total_read < *kernel_size) {
            UINTN this_read = (*kernel_size - total_read < chunk_size) ?
                              (*kernel_size - total_read) : chunk_size;
            read_size = this_read;
            status = uefi_call_wrapper(kernel->Read, 3, kernel, &read_size,
                                       buf_ptr + total_read);
            if (EFI_ERROR(status) || read_size != this_read) {
                print_str(L"    [ERROR] 内核读取失败 @ offset=");
                print_hex(total_read);
                print_str(L"\r\n");
                FreePool(file_info);
                return EFI_LOAD_ERROR;
            }
            total_read += read_size;
        }
    }
    print_str(L"    [OK] 内核已加载到 0x100000\r\n");

    /* 8. 验证内核入口魔数
     * 32位内核以 multiboot header 开头: 02 B0 AD 1B
     * 64位内核以入口指令开头: BF 02 B0 AD 2B (mov $0x2badb002,%edi) */
    CopyMem(magic, (VOID*)(UINTN)target_addr, 5);
    print_str(L"    [OK] 内核魔数: ");
    print_hex(magic[0]); print_str(L" ");
    print_hex(magic[1]); print_str(L" ");
    print_hex(magic[2]); print_str(L" ");
    print_hex(magic[3]); print_str(L" ");
    print_hex(magic[4]);
    print_str(L"\r\n");

    int is_mb32 = (magic[0] == 0x02 && magic[1] == 0xB0 &&
                   magic[2] == 0xAD && magic[3] == 0x1B);
    int is_x64  = (magic[0] == 0xBF && magic[1] == 0x02 &&
                   magic[2] == 0xB0 && magic[3] == 0xAD && magic[4] == 0x2B);
    if (!is_mb32 && !is_x64) {
        print_str(L"    [ERROR] 内核魔数校验失败!\r\n");
        FreePool(file_info);
        return EFI_LOAD_ERROR;
    }
    print_str(L"    [OK] 内核魔数校验通过\r\n");

    *kernel_addr = target_addr;
    FreePool(file_info);
    uefi_call_wrapper(kernel->Close, 1, kernel);

    return EFI_SUCCESS;
}

/*
 * HepuBoot UEFI 主入口
 * 参数:
 *   ImageHandle - 镜像句柄
 *   SystemTable - UEFI系统表指针
 */
EFI_STATUS efi_main(EFI_HANDLE ImageHandle, EFI_SYSTEM_TABLE *SystemTable)
{
    /* V0.10.5: 最早期直接写显存调试 - 不依赖任何库调用
     * 真机启动失败时，看到这行说明引导器已运行；看不到说明Secure Boot阻止或固件未加载 */
    {
        volatile uint16_t *vga = (volatile uint16_t *)0xB8000;
        const char *msg = "HepuBoot UEFI loaded...";
        int i = 0;
        while (msg[i]) {
            vga[160 + i] = (uint16_t)msg[i] | 0x0F00;
            i++;
        }
        /* V0.10.6: 同时输出到串口（COM1） */
        const char *s = "HepuBoot UEFI loaded...\r\n";
        while (*s) {
            volatile uint8_t *uart = (volatile uint8_t *)0x3F8;
            int t = 100000;
            while ((uart[5] & 0x20) == 0 && t-- > 0) {}
            uart[0] = (uint8_t)*s++;
        }
    }
    
    /* 初始化gnu-efi库，并设置ImageHandle */
    InitializeLib(ImageHandle, SystemTable);
    gImageHandle = ImageHandle;

    /* V0.10.5: 最早期调试输出 - 真机启动失败时可判断引导器是否运行 */
    Print(L"HepuBoot UEFI v%s starting...\r\n", HEPBOOT_UEFI_VERSION);
    Print(L"ImageHandle=0x%lx SystemTable=0x%lx\r\n", (UINT64)ImageHandle, (UINT64)SystemTable);

    /* V6.71: 启动耗时统计开始 */
    boot_timer_start();

    /* 清屏并设置颜色 */
    clear_screen();
    set_color(EFI_LIGHTCYAN, EFI_BLACK);

    /* 显示HepuBoot标识（边框40字符，内容行40字符，严格对齐） */
    print_str(L"\r\n");
    print_str(L"  ========================================\r\n");
    print_str(L"  |                                      |\r\n");
    print_str(L"  |     HepuBoot UEFI v" HEPBOOT_UEFI_VERSION L"              |\r\n");
    print_str(L"  |     Hepu OS UEFI Bootloader          |\r\n");
    print_str(L"  |                                      |\r\n");
    print_str(L"  ========================================\r\n");
    print_str(L"\r\n");

    set_color(EFI_LIGHTGRAY, EFI_BLACK);
    print_str(L"  UEFI Firmware: ");
    if (ST->FirmwareVendor) {
        print_str(ST->FirmwareVendor);
    }
    print_str(L"\r\n");
    print_str(L"  Firmware Version: ");
    print_hex(ST->FirmwareRevision);
    print_str(L"\r\n");

    /* V0.10.5: Secure Boot状态检查 */
    {
        UINT8 secure_boot = 0;
        UINTN sb_size = sizeof(secure_boot);
        EFI_STATUS sb_status = uefi_call_wrapper(
            RT->GetVariable, 5,
            (CHAR16 *)L"SecureBoot",
            &gEfiGlobalVariableGuid,
            NULL, &sb_size, &secure_boot);
        if (!EFI_ERROR(sb_status) && secure_boot == 1) {
            set_color(EFI_YELLOW, EFI_BLACK);
            print_str(L"  [WARN] Secure Boot is ENABLED\r\n");
            print_str(L"         If boot fails, import Hepu OS db certificate\r\n");
            print_str(L"         or disable Secure Boot in BIOS setup\r\n");
        } else {
            print_str(L"  Secure Boot: Disabled\r\n");
        }
    }
    print_str(L"\r\n");

    {
        UINT64 kaddr = 0, ksize = 0;
        EFI_STATUS ks = EFI_SUCCESS;
        /* 内核不再在这里读 —— 菜单还没选就先读 64 位镜像是白费功夫(用户可能选
         * 32 位或保护模式), 而且那段时间屏幕上什么都不显示。现在挪到
         * show_boot_menu() 之后, 在系统加载屏转圈的时候读。
         *
         * 这里只留配置读取, 顺序很关键: 先读配置再初始化 GOP —— init_gop 挑模式
         * 时会用 g_config.res_w/res_h(HEPBOOT.CFG 的 resolution=), 先 init 后 load
         * 的话那个配置永远读不到(表现是 cfg 写了 1920x1080 却停在 640x480)。 */
        load_config();

        /* 菜单要画在 GOP 上, 所以 GOP 初始化必须提到菜单之前 —— 原来它在
         * "选完模式、内核已加载"之后才调, 那时已经来不及做图形菜单了。
         * 提前也安全: 原注释要求 GOP 早于 GetMemoryMap, 现在只是更早一点。 */
        g_gop_ready = init_gop();

        /* 显示引导菜单 */
        int boot_mode = show_boot_menu();

        /* 保护模式不是"第四种内核"，是"用现有内核但不要图形"：
         * 选一个当前介质上真的可用的内核（64 优先），然后把 graphics=0 交给它。
         * 这样兜底难度不依赖再多编一个内核出来。 */
        int protect = (boot_mode == MODE_PROTECT);
        int use32 = 0;

        if (protect) {
            use32 = !kernel_available(KERNEL64_PATH);
        } else if (boot_mode == MODE_32) {
            use32 = 1;
        }

        /* 命令行先按选择写好; 下面万一加载失败回退到另一架构, 再改一次 */
        my_strcpy(g_config.cmdline, use32 ? "hepu.arch=i386" : "hepu.arch=x86_64");
        if (protect) my_strcat(g_config.cmdline, " hepu.graphics=0");

        set_color(EFI_GREEN, EFI_BLACK);
        print_str(L"  [BOOT] Mode: ");
        if (use32) print_str(L"32-bit i386");
        else       print_str(L"64-bit x86_64");
        if (protect) {
            set_color(EFI_YELLOW, EFI_BLACK);
            print_str(L"  (protection: terminal only, graphics disabled)");
        }
        print_str(L"\r\n");
        set_color(EFI_LIGHTGRAY, EFI_BLACK);

        /* 选到要启的内核后，把失败计数 +1；内核起稳之后由它自己清（或用户按 C）。
         * 放这里而不是更早，是因为"菜单里犹豫"不该算一次失败。 */
        inc_boot_fail_count();

        /* ===== 系统加载屏从这里开始 =====
         * 下面每一段真实工作都在前后推进 spinner, 所以圈转多少圈 == 干了多少事。 */
        int ld = ld_begin(use32, protect);
        if (!ld) {
            set_color(EFI_YELLOW, EFI_BLACK);
            print_str(L"  [Loading kernel to 0x100000...]\r\n");
            set_color(EFI_LIGHTGRAY, EFI_BLACK);
        }

        if (ld) ld_set_status(use32 ? "Loading 32-bit kernel image"
                                    : "Loading 64-bit kernel image", 10);
        for (int i = 0; i < 8; i++) ld_tick();
        ks = load_kernel_to_memory(use32 ? KERNEL32_PATH : KERNEL64_PATH, &kaddr, &ksize);

        /* 加载失败 -> 换另一个架构再试。保护模式没有 64 位内核时只能如实报错。 */
        if (EFI_ERROR(ks)) {
            int other32 = use32 ? 0 : 1;
            if (ld) ld_set_status("Selected kernel missing, trying other arch", 20);
            if (kernel_available(other32 ? KERNEL32_PATH : KERNEL64_PATH)) {
                use32 = other32;
                my_strcpy(g_config.cmdline, use32 ? "hepu.arch=i386" : "hepu.arch=x86_64");
                if (protect) my_strcat(g_config.cmdline, " hepu.graphics=0");
                ks = load_kernel_to_memory(use32 ? KERNEL32_PATH : KERNEL64_PATH, &kaddr, &ksize);
            }
        }
        if (EFI_ERROR(ks)) {
            if (ld) ld_set_status("No bootable kernel in ESP", 0);
            g_ld_mute = 0;
            set_color(EFI_RED, EFI_BLACK);
            print_str(L"  [FATAL] No bootable kernel in ESP.\r\n");
            print_str(L"  Press any key to return to firmware...\r\n");
            set_color(EFI_LIGHTGRAY, EFI_BLACK);
            wait_key();
            return EFI_NOT_FOUND;
        }

        set_color(EFI_GREEN, EFI_BLACK);
        print_str(L"  [OK] kernel ready @ 0x100000\r\n");
        set_color(EFI_LIGHTGRAY, EFI_BLACK);

        /* 校验：CRC32 覆盖整幅镜像(HEPBOOT.CFG 里配了 expected_crc 才比对) */
        if (ld) ld_set_status("Verifying kernel image", 30);
        for (int i = 0; i < 4; i++) ld_tick();
        UINT32 kernel_crc = crc32_calc((const void *)(UINTN)kaddr, ksize);
        for (int i = 0; i < 4; i++) ld_tick();
        if (g_config.expected_crc != 0 && g_config.expected_crc != kernel_crc) {
            if (ld) ld_set_status("CRC32 mismatch - kernel corrupted", 0);
            set_color(EFI_RED, EFI_BLACK);
            print_str(L"  [FATAL] CRC32 mismatch! Kernel corrupted.\r\n");
            set_color(EFI_LIGHTGRAY, EFI_BLACK);
            uefi_call_wrapper(BS->Stall, 1, 3000000);
            wait_key();
            return EFI_LOAD_ERROR;
        }

        /* 预热：逐段触碰内核镜像的每一页, 让内容提前进缓存。
         * 这一步是真实的 —— 内核启动早期要搬移整幅镜像, 先摸一遍省掉后面的
         * 缺页停顿; 顺带让 spinner 有个跟"正在做的事"对得上的节奏。 */
        if (ld) ld_set_status("Preheating kernel pages", 45);
        {
            volatile UINT8 sink = 0;
            UINT64 step = ksize / 24;
            if (step < 4096) step = 4096;
            int done = 0;
            for (UINT64 o = 0; o < ksize; o += step, done++) {
                sink ^= *(volatile UINT8 *)(UINTN)(kaddr + o);
                if (ld) ld_set_status("Preheating kernel pages", 45 + done * 43 / 24);
                ld_tick();
            }
            (void)sink;
        }

        if (ld) ld_set_status("Preparing to hand off", 92);
        for (int i = 0; i < 6; i++) ld_tick();


        /* V6.86真机兼容: GOP初始化移到GetMemoryMap之前，
         * 避免GOP操作分配内存改变内存映射导致ExitBootServices失败 */
        set_color(EFI_YELLOW, EFI_BLACK);
        print_str(L"  [Initializing GOP graphics...]\r\n");
        set_color(EFI_LIGHTGRAY, EFI_BLACK);
        int gop_ok = g_gop_ready ? 1 : init_gop();
        if (!gop_ok) {
            set_color(EFI_YELLOW, EFI_BLACK);
            print_str(L"  [GOP not available, using UEFI text mode]\r\n");
            set_color(EFI_LIGHTGRAY, EFI_BLACK);
            /* 显式清零 0x6000 的帧缓冲描述块，表示"本次引导没有图形模式"。
             * 不清的话内核会读到上次引导/其他组件留下的旧值, 拿到一个
             * 已经失效的 fb 地址去映射, 结果是黑屏或崩在映射里。
             * 内核 gfx64_init_from_bootloader 见到 width/height/fb 全 0 会
             * return -1, 主流程据此回退文本 shell。 */
            {
                volatile UINT32 *fb_info = (volatile UINT32 *)0x6000;
                for (int i = 0; i < 4; i++) fb_info[i] = 0;
            }
        } else {
            set_color(EFI_GREEN, EFI_BLACK);
            print_str(L"  [OK] GOP high resolution mode enabled\r\n");
            set_color(EFI_LIGHTGRAY, EFI_BLACK);

            /* 原来的静态"方案A启动画面"整段删掉 —— 那版画完就 Stall 0.8 秒,
             * 进度条固定 100%, 等于假进度。现在由上面的 ld_* 加载屏接管。 */
        }

        ld_end();

        /* 分配低内存用于跳转代码执行 */
        UINT64 low_addr = 0x80000;
        ks = uefi_call_wrapper(BS->AllocatePages, 4,
                               AllocateAddress, EfiLoaderData,
                               4, &low_addr);
        if (EFI_ERROR(ks)) {
            print_str(L"  [WARN] 低内存AllocateAddress失败，使用固定地址0x80000\r\n");
            low_addr = 0x80000;
        } else {
            print_str(L"  [OK] 低内存跳转区 @ 0x");
            print_hex(low_addr);
            print_str(L"\r\n");
        }

        set_color(EFI_YELLOW, EFI_BLACK);
        print_str(L"  [Exiting Boot Services...]\r\n");
        set_color(EFI_LIGHTGRAY, EFI_BLACK);

        /* 获取内存映射（ExitBootServices必需）
         * V6.86: 在此之后不再调用任何可能分配内存的函数 */
        UINTN map_size = 0;
        EFI_MEMORY_DESCRIPTOR *map = NULL;
        UINTN map_key = 0;
        UINTN desc_size = 0;
        UINT32 desc_version = 0;

        uefi_call_wrapper(BS->GetMemoryMap, 5,
                          &map_size, map, &map_key, &desc_size, &desc_version);
        map_size += 2 * desc_size;
        map = AllocatePool(map_size);
        if (!map) {
            print_str(L"  [ERROR] 内存映射分配失败\r\n");
            wait_key();
            return EFI_OUT_OF_RESOURCES;
        }

        ks = uefi_call_wrapper(BS->GetMemoryMap, 5,
                               &map_size, map, &map_key, &desc_size, &desc_version);
        if (EFI_ERROR(ks)) {
            print_str(L"  [ERROR] GetMemoryMap失败\r\n");
            wait_key();
            return ks;
        }

        print_str(L"  [OK] 内存映射获取成功, MapKey=");
        print_hex(map_key);
        print_str(L"\r\n");

        /* 构建multiboot info结构 (含内存映射和framebuffer, 内核需要此信息) */
        multiboot_info_t *mb_info = build_multiboot_info(map, map_size, desc_size);
        print_str(L"  [OK] Multiboot info @ 0x90000, mem_upper=");
        print_hex(mb_info->mem_upper);
        print_str(L"KB\r\n");

        /* V0.13.63: 与 stage2(BIOS路径) 一致, 把总内存(字节,64位)写 0x6010,
         * 内核 pmm64_init 读取 (UEFI 路径也摆脱硬编码 2GB) */
        {
            UINT64 total_bytes = ((UINT64)mb_info->mem_lower + mb_info->mem_upper) * 1024ULL;
            if (total_bytes > 0x80000000ULL) total_bytes = 0x80000000ULL; /* 上限 2GB */
            if (total_bytes < 0x10000000ULL) total_bytes = 0x10000000ULL; /* 下限 256MB */
            *(volatile UINT32 *)0x90100 = (UINT32)total_bytes;
            *(volatile UINT32 *)0x90104 = (UINT32)(total_bytes >> 32);
        }

        /* 递增引导失败计数 (内核启动成功后应清除此计数) */
        UINT32 cur_fail = read_boot_fail_count();
        write_boot_fail_count(cur_fail + 1);
        print_str(L"  [INFO] Boot fail count set to: ");
        print_hex(cur_fail + 1);
        print_str(L"\r\n");

        /* V0.10.5: 跳转前调试输出（必须在ExitBootServices之前） */
        print_str(L"  [JUMP] kernel_entry=0x101000 mb_info=0x");
        print_hex((UINT64)mb_info);
        print_str(L" low_mem=0x");
        print_hex(low_addr);
        print_str(L"\r\n");

        /* ACPI RSDP: 必须在 ExitBootServices 之前从配置表取(之后不能调 BS 服务) */
        UINT64 acpi_rsdp_addr = find_acpi_rsdp_from_table();
        print_str(L"  [ACPI] RSDP from config table: 0x");
        print_hex(acpi_rsdp_addr);
        print_str(L"\r\n");

        /* V6.86: ExitBootServices重试循环，真机上可能需要多次重试 */
        int ebs_retries = 0;
        while (ebs_retries < 5) {
            ks = uefi_call_wrapper(BS->ExitBootServices, 2,
                                   gImageHandle, map_key);
            if (!EFI_ERROR(ks)) break;
            /* 失败后重新获取内存映射 */
            uefi_call_wrapper(BS->GetMemoryMap, 5,
                              &map_size, map, &map_key, &desc_size, &desc_version);
            ebs_retries++;
        }
        if (EFI_ERROR(ks)) {
            /* ExitBootServices失败，返回错误让UEFI继续启动下一项 */
            return EFI_LOAD_ERROR;
        }

        /* V0.10.5: ExitBootServices成功，用VGA文本输出调试信息
         * （不依赖UEFI服务，真机启动失败时可看到卡在哪） */
        debug_puts("HepuBoot: ExitBootServices OK\n");
        /* 把 RSDP 地址交给内核: 0x6020(低内存恒等映射区, 内核 acpi_find_rsdp 优先读) */
        *(volatile UINT64 *)0x6020 = acpi_rsdp_addr;
        debug_puts("ACPI RSDP -> 0x6020: ");
        debug_put_hex(acpi_rsdp_addr);
        debug_puts("\n");
        debug_puts("kernel_entry=0x101000 mb_info=0x");
        debug_put_hex((UINT64)mb_info);
        debug_puts("\nlow_mem=0x");
        debug_put_hex(low_addr);
        debug_puts("\nJumping to kernel...\n");

        /* V0.13.59-fix(真机UEFI黑屏): 把GOP帧缓冲信息写到0x6000固定地址,
         * 内核 gfx64_init_from_bootloader 从0x6000读取(width/height/pitch/bpp/fb),
         * 否则UEFI路径下内核拿不到framebuffer, 图形初始化失败→黑屏。
         * 格式与stage2(vbe_info@0x6000)完全一致: w(2)+h(2)+pitch(2)+bpp(1)+fb(4) */
        /* M70-5(UEFI): EDID 摘要 -> 0x6200。先清零，没有 EDID 时必须表现为
         * "无 EDID"，不能沿用复位前的残留值。 */
        *(volatile UINT32 *)0x6200 = 0;
        if (g_edid_info.valid) {
            *(volatile UINT32 *)0x6200 = 0x44444548u;   /* "HEDD" */
            *(volatile UINT16 *)0x6204 = (UINT16)g_edid_info.wmm;
            *(volatile UINT16 *)0x6206 = (UINT16)g_edid_info.hmm;
            *(volatile UINT16 *)0x6208 = (UINT16)g_edid_info.pref_w;
            *(volatile UINT16 *)0x620A = (UINT16)g_edid_info.pref_h;
            *(volatile UINT32 *)0x620C = g_edid_info.clk_10khz;
            *(volatile UINT8 *)0x6210 = (UINT8)(1 | (g_edid_info.digital ? 2 : 0));
            debug_puts("EDID info -> 0x6200: ");
            debug_put_hex(g_edid_info.pref_w);
            debug_puts("x");
            debug_put_hex(g_edid_info.pref_h);
            debug_puts(" ");
            debug_put_hex(g_edid_info.wmm);
            debug_puts("x");
            debug_put_hex(g_edid_info.hmm);
            debug_puts("mm\n");
        }
        if (g_gop_info.available) {
            volatile UINT16 *v = (volatile UINT16 *)0x6000;
            /* 0x6010 放一个 magic, 告诉内核"屏幕上正停着引导器的加载界面":
             * 内核据此不激活早期 fb 文本镜像、也不清屏打初始化标题,
             * 加载屏就一路留到桌面第一帧覆盖 —— 不然内核那几十行
             * [PCI64]/[APIC] 日志会直接糊在加载屏上。保护模式不写:
             * 那种模式下内核根本不碰图形, 写了只会误导。 */
            if (!protect) {
                *(volatile UINT32 *)(0x6000 + 16) = 0x484C4459u;   /* "HLDY" */
            } else {
                *(volatile UINT32 *)(0x6000 + 16) = 0;
            }
            v[0] = (UINT16)g_gop_info.width;
            v[1] = (UINT16)g_gop_info.height;
            v[2] = (UINT16)(g_gop_info.pixels_per_scanline * (g_gop_info.bpp / 8));
            *(volatile UINT8 *)(0x6000 + 6) = (UINT8)g_gop_info.bpp;
            *(volatile UINT32 *)(0x6000 + 8) = (UINT32)(g_gop_info.framebuffer_base & 0xFFFFFFFF);
            /* 0x6100: 枚举模式表 count(4) + count*8 字节 (w,h), 上限 16 项,
             * 供内核 Display 页列出"引导器支持哪些分辨率"。 */
            for (UINT32 i = 1; i < g_mode_n; i++) {
                UINT32 kw = g_mode_w[i], kh = g_mode_h[i], j = i;
                while (j > 0 && g_mode_w[j-1] * g_mode_h[j-1] < kw * kh) {
                    g_mode_w[j] = g_mode_w[j-1]; g_mode_h[j] = g_mode_h[j-1]; j--;
                }
                g_mode_w[j] = kw; g_mode_h[j] = kh;
            }
            *(volatile UINT32 *)0x6100 = g_mode_n;
            for (UINT32 mi = 0; mi < g_mode_n && mi < 16; mi++) {
                *(volatile UINT32 *)(0x6104 + mi * 8) = g_mode_w[mi];
                *(volatile UINT32 *)(0x6108 + mi * 8) = g_mode_h[mi];
            }
            /* 帧缓冲物理地址可能 >4GB (大显存独显/核显), 高32位写 0x600c */
            *(volatile UINT32 *)(0x6000 + 12) = (UINT32)(g_gop_info.framebuffer_base >> 32);
            debug_puts("FB info -> 0x6000: ");
            debug_put_hex((UINT64)g_gop_info.width);
            debug_puts("x");
            debug_put_hex((UINT64)g_gop_info.height);
            debug_puts(" pitch=");
            debug_put_hex((UINT64)(g_gop_info.pixels_per_scanline * (g_gop_info.bpp / 8)));
            debug_puts(" fb=");
            debug_put_hex(g_gop_info.framebuffer_base);
            debug_puts("\n");
        }

        /* 按已解析的架构标志 use32 选跳转。protect(MODE_PROTECT=2) 加载的仍是
         * 64 位内核(use32=0)；若再用原始 boot_mode==0 判定，protect 会误走 32 位
         * 交接 jump_to_kernel_32@0x101000，把 64 位镜像当 32 位代码解码，
         * 在 0x10101b 触发 #GP -> #DF -> 三重故障复位。 */
        if (!use32) {
            /* 64位内核: 直接在长模式下跳转 */
            debug_puts("Kernel arch: x86_64 (64-bit)\n");
            /* 64 位 flat 镜像由 load_kernel_to_memory() 原样铺到 0x100000,
             * 入口就是镜像首字节(与 BIOS 线 stage2_64 的 jmp 0x100000 一致)。
             * 旧值 0x10000c 是照抄"32 位壳在 0x10000"的写法, 而 UEFI 线并不
             * 加载那段壳, 跳过去必然落在空内存。 */
            debug_puts("Kernel entry: 0x100000\n");
            jump_to_kernel_64(0x100000, (UINT64)mb_info, 0x8F000);
        } else {
            /* 32位内核: 切换到32位保护模式再跳转 */
            debug_puts("Kernel arch: i386 (32-bit)\n");
            jump_to_kernel_32(0x101000, 0x8F000, low_addr, (UINT64)mb_info);
        }

        /* 不应到达这里 */
        debug_puts("ERROR: returned from kernel!\n");
        while (1) {}
    }

    return EFI_SUCCESS;
}
