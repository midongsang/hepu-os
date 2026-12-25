/* ============================================================================
 * 赫普OS 64位 - 图形桌面运行器（Hepu Desktop 专用）
 * V0.13.3: 移除经典桌面（desktop64_draw 等），统一由 Hepu Desktop 承担全部桌面渲染
 * 参考现代系统（Windows DWM / Wayland compositor）：单一合成器 + 分层渲染
 * ========================================================================== */

#include <stdint.h>
#include <stddef.h>

extern void vga_puts(const char *s);
extern int gfx64_init_from_bootloader(void);
extern void gfx64_get_info(int *width, int *height, int *bpp);

/* 输入 */
extern int keyboard64_haschar(void);
extern int keyboard64_getchar(void);
extern void mouse64_update(int screen_width, int screen_height);
extern void mouse64_get_pos(int *x, int *y);
extern int mouse64_get_left(void);
extern int mouse64_get_right(void);

/* V0.13.5: 统一输入抽象层 (USB/PS2 归一化) */
#include "uproc.h"
#include "boot_guard.h"
#include "display_backend.h"

/* USB HID 鼠标 */
extern int usb64_init(void);
extern void usb64_poll(void);
extern int usb64_mouse_available(void);
extern void usb64_mouse_get(int *x, int *y, int *left, int *right);
/* USB HID 键盘 */
extern int usb64_kbd_available(void);
extern int usb64_kbd_haschar(void);
extern int usb64_kbd_getchar(void);

static int desktop_initialized = 0;
static int screen_width = 0;
static int screen_height = 0;
/* OPEN-06：gui 服务的真实后端判据。只有桌面主循环真正启动后才置 running，
 * heartbeat 随主循环推进；文本模式/图形初始化失败时两者保持 0，gui 仍是 STUB。 */
volatile uint64_t g_gui64_heartbeat = 0;
volatile int g_gui64_running = 0;

int desktop64_gui_ready(void)
{
    return g_gui64_running && g_gui64_heartbeat != 0;
}
volatile int g_desktop64_bsp_pin = 0;
int hepu_nographics = 0;  /* hepu.nographics: 默认图形模式，要文本改1 */
/* P3: hepu_dev_mode 全局变量已移除，改为 per-process 会话级（hepu_is_dev） */

/* 图形模式初始化（读取bootloader传递的VBE信息） */
int desktop64_init(void)
{
    if (hepu_nographics) {
        vga_puts("[DESKTOP64] nographics=1, skipping GUI\n");
        return -1;
    }
    int bpp;
    int edid_w = 0, edid_h = 0;
    {
        extern int hs_edid_summary(int *, int *, int *, int *);
        hs_edid_summary(0, 0, &edid_w, &edid_h);
    }
    boot_ev_stage(2, "GFX-REQ", 0, 1920, 1080, 32, edid_w, edid_h,
                  "UEFI GOP/dispi preferred");
    int gfx_rc = gfx64_init_from_bootloader();
    gfx64_get_info(&screen_width, &screen_height, &bpp);

    /* 图形不可用: 无 framebuffer 描述, 或 gfx64 内部初始化失败。
     * 两条都归到同一个文本模式兜底, 并把 hepu_nographics 置 1 —— 这样
     * shell 的 gui 命令知道当前是文本模式, 不会假装还能再拉一次桌面。
     * 串口单独打一行 [GFX-FALLBACK]: 真机 UEFI 下 0xB8000 不可见, 屏幕
     * 上可能一片黑, 这行是唯一能确认"已经走了兜底"的证据。 */
    if (gfx_rc != 0 || screen_width == 0 || screen_height == 0) {
        if (gfx_rc != 0)
            vga_puts("[DESKTOP64] gfx64 init failed, using text mode\n");
        else
            vga_puts("[DESKTOP64] No VBE/GOP mode, using text mode\n");
        { extern void serial_puts(uint16_t, const char *);
          serial_puts(0x3F8, "[GFX-FALLBACK] graphics unavailable, text console only\n"); }
        boot_ev_stage(3, "GFX-INIT", gfx_rc ? -1 : -2, 1920, 1080, 32,
                      edid_w, edid_h,
                      gfx_rc ? "gfx64 init failed" : "no GOP mode");
        {
            char ev[4096];
            int n = boot_ev_format_last(ev, (int)sizeof(ev), 20);
            (void)n;
            char line[96];
            int k = 0;
            for (int i = 0; ev[i] || k; i++) {
                if (ev[i] == '\n' || ev[i] == 0) {
                    line[k] = 0;
                    if (k) vga_puts(line);
                    k = 0;
                    if (!ev[i]) break;
                } else if (k < 95) {
                    line[k++] = ev[i];
                }
            }
        }
        hepu_nographics = 1;
        return -1;
    }
    boot_ev_stage(3, "GFX-INIT", 0, screen_width, screen_height, bpp,
                  edid_w, edid_h, "GOP framebuffer ready");

    vga_puts("[DESKTOP64] Desktop initialized: ");
    char buf[16];
    int n = screen_width, i = 0;
    char tmp[8];
    do { tmp[i++] = n % 10 + '0'; } while ((n /= 10) > 0);
    int j = 0;
    while (i > 0) buf[j++] = tmp[--i];
    buf[j++] = 'x';
    n = screen_height; i = 0;
    do { tmp[i++] = n % 10 + '0'; } while ((n /= 10) > 0);
    while (i > 0) buf[j++] = tmp[--i];
    buf[j] = 0;
    vga_puts(buf);
    vga_puts("\n");

    desktop_initialized = 1;
    return 0;
}

/* 桌面主循环：唯一前台桌面是 ring3 desk_shell（/bin/udesk64.elf）。
 * hpdesk 不再作为默认或回退：desk_start() 返回即表示用户桌面未启动或已退出，
 * 由 kernel_main 落到文本模式 shell。 */
volatile uint64_t g_gui64_last_heartbeat_ms = 0;

/* 由 sys_sleep 的用户桌面阶段周期调用：桌面进程把 CPU 让进内核睡眠时，
 * 内核替它泵后台网络/DHCP/服务监督与 gui 心跳。 */
void desktop64_service_poll(void)
{
    if (!g_gui64_running) return;
    g_gui64_heartbeat++;
    extern uint64_t pit64_get_ms(void);
    static uint64_t last_tick = 0;
    uint64_t now = pit64_get_ms();
    g_gui64_last_heartbeat_ms = now;
    if (now - last_tick < 20) return;
    last_tick = now;
    extern void net64_poll(void);
    extern int dhcp64_poll(void);
    extern void services_monitor_poll(void);
    net64_poll();
    dhcp64_poll();
    services_monitor_poll();
}

/* 最终桌面的首帧/存活性阶段。返回 0 表示桌面进程启动并退出（正常或崩溃），
 * 返回非 0 表示失败；两者都交回 kernel_main 走文本模式兜底。 */
int desktop64_run(void)
{
    if (!desktop_initialized) {
        if (desktop64_init() != 0) {
            vga_puts("[DESKTOP64] Failed to initialize desktop\n");
            return -1;
        }
    }

    /* P3.6: USB 必须在切入用户桌面之前初始化；desk_shell 直接读 SYS_INPUT_POLL，
     * 整个桌面生命周期里 hepu_exec 不返回，不能把 USB 枚举放到之后。 */
    if (usb64_init() == 0) {
        vga_puts("[DESKTOP64] USB HID subsystem ready (pre-desktop)\n");
    }
    {
        extern void keyboard64_flush(void);
        extern void usb64_kbd_flush(void);
        keyboard64_flush();
        usb64_kbd_flush();
        extern void hs_input_init(int w, int h);
        hs_input_init(screen_width, screen_height);
        extern void hs_input_reset_after_session(void);
        hs_input_reset_after_session();
    }

#ifdef HEPU_ATA_HILBA_TEST
    {
        extern int ide64_selftest_high_lba(int drive, uint64_t n_lba, const uint32_t *lbas);
        static const uint32_t lbas[] = { 0u, 0x1000u, 0x20000u, 0x3FFFFu, 0x7F000u };
        ide64_selftest_high_lba(1, (uint64_t)(sizeof(lbas) / sizeof(lbas[0])), lbas);
    }
#endif
#ifdef HEPU_SEC19_PROBE
    {
        extern void vga_put_hex(uint64_t);
        extern int hepu_exec(const char *path, int argc, const char *const *argv);
        static const char *const sec19_argv[] = { "/bin/ps.elf" };
        vga_puts("[SEC19] probe exec /bin/ps.elf\n");
        int pr = hepu_exec("/bin/ps.elf", 1, sec19_argv);
        vga_puts("[SEC19] probe done ret=");
        vga_put_hex((uint64_t)pr);
        vga_puts("\n");
    }
#endif

    /* OPEN-06：gui 服务升级为真实后端，心跳从进入用户桌面起由
     * desktop64_service_poll() 在 sys_sleep 中推进。 */
    g_gui64_running = 1;
    g_gui64_heartbeat = 1;
    g_desktop64_bsp_pin = 1;
    {
        extern void services_gui_refresh(void);
        services_gui_refresh();
    }
    /* K2.1: late boot 服务（residentd）必须在进入用户桌面、AP 开始承接 fork
     * 之前同步拉起。此前拖到 desktop64_service_poll 里首启，会卡在 BSP 的
     * sys_sleep 中同步等待 1s，超时后反复 spawn 多个 residentd 并在同一 AP
     * 上并发 hepu_exec，最终栈损坏（STACK SMASHING）。 */
    {
        extern int services_start_boot_late(void);
        services_start_boot_late();
    }

    extern int desk_start(uint32_t);
    extern uint32_t desk_scale_hint(void);
    vga_puts("[DESKTOP64] Starting final userspace desktop (udesk)\n");
    int rc = desk_start(desk_scale_hint());

    /* 走到这里说明用户桌面没有起来、或者运行后退出了/崩溃了。 */
    g_gui64_running = 0;
    g_desktop64_bsp_pin = 0;
    vga_puts("[DESKTOP64] userspace desktop ended rc=");
    { extern void vga_put_hex(uint64_t); vga_put_hex((uint64_t)(unsigned)rc); }
    vga_puts(" -> falling back to text mode\n");
    return -1;
}

/* 将 64 位图形帧缓冲切成 80x25 文本控制台，供桌面启动失败后的 shell 使用。
 * 保留串口同步输出；无帧缓冲时静默返回，文本 shell 仍走串口。 */
void desktop64_text_fallback_begin(void)
{
    extern const fb_desc_t *gfx64_fb_desc(void);
    extern void fb_text_console_begin(uint8_t *fb, int w, int h, int pitch, int bpp);
    const fb_desc_t *d = gfx64_fb_desc();
    if (!d || !d->phys || !d->width || !d->height) return;
    fb_text_console_begin((uint8_t *)(uintptr_t)d->phys,
                          (int)d->width, (int)d->height,
                          (int)d->pitch, (int)d->bpp);
    vga_puts("[DESKTOP64] text-mode console active on framebuffer\n");
}
