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

/* Hepu Desktop 接口 */
extern int hpdesk_init(int width, int height);
extern void hpdesk_render(void);
extern void hpdesk_handle_key(int key);
extern void hpdesk_update_mouse(int x, int y);
extern void hpdesk_handle_pending_app(int app);
int g_dbg_after_game_frames = 0;
/* G2 修复: 桌面主循环跑在 BSP idle 上下文里, 不能被 process64 定时调度切走。
 * 外部 X11 会话期间置 0，允许调度器运行 Xorg/Xash 子进程；会话返回后置 1。 */
volatile int g_desktop64_bsp_pin = 0;
extern void hpdesk_mark_dirty(void);
extern void hpdesk_claim_owner(void);
extern void hpdesk_deskstate_drain(void);
extern void hpdesk_mouse_down(int x, int y);
extern void hpdesk_mouse_up(int x, int y);
extern void hpdesk_handle_click(int x, int y);
extern void hpdesk_handle_right_click(int x, int y);
extern int hpdesk_take_external_launch(char *app_id, int app_id_cap,
                                       char *entry, int entry_cap,
                                       char *runtime, int runtime_cap);
extern void hpdesk_external_session_begin(void);
extern void hpdesk_external_session_end(void);

/* 输入 */
extern int keyboard64_haschar(void);
extern int keyboard64_getchar(void);
extern void mouse64_update(int screen_width, int screen_height);
extern void mouse64_get_pos(int *x, int *y);
extern int mouse64_get_left(void);
extern int mouse64_get_right(void);

extern void shell64_run(void);
extern int g_pending_app;

/* V0.13.5: 统一输入抽象层 (USB/PS2 归一化) */
#include "hsinput.h"
#include "uproc.h"
#include "boot_guard.h"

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
int hepu_nographics = 0;  /* hepu.nographics: 默认图形模式，要文本改1 */
/* P3: hepu_dev_mode 全局变量已移除，改为 per-process 会话级（hepu_is_dev） */

static int desktop64_streq(const char *a, const char *b)
{
    while (*a && *a == *b) { a++; b++; }
    return *a == *b;
}

/* G1/I2: 桌面全屏外部应用会话.
 * 主循环在 hepu_exec 中同步阻塞 => 桌面不再渲染/消费输入; Xorg 以 fbdev mmap
 * 取得前台所有权并绘制; 脚本/Xash 退出后 sys_exit 自动释放 owner 并恢复模式,
 * 这里兜底 restore + 清残留键鼠 + 刷新 registry + 整屏重绘回到桌面. */
static void desktop64_run_external_session(const char *app_id,
                                           const char *entry,
                                           const char *runtime)
{
    extern void vga_put_hex(uint64_t);
    extern void keyboard64_flush(void);
    extern void usb64_kbd_flush(void);
    extern int gfx64_fb_mode_restore(void);
    extern int gfx64_fb_mode_switched(void);

    vga_puts("[GAME] session begin id=");
    vga_puts(app_id);
    vga_puts(" runtime=");
    vga_puts(runtime);
    vga_puts(" entry=");
    vga_puts(entry);
    vga_puts("\n");
    g_desktop64_bsp_pin = 0;
    hpdesk_external_session_begin();
    keyboard64_flush();
    usb64_kbd_flush();
    hs_input_reset_after_session();

    int rc;
    { extern void process64_kernel_exec_enter(void);
      extern void process64_kernel_exec_leave(void);
    process64_kernel_exec_enter();
    if (desktop64_streq(runtime, "session-x11")) {
        const char *argv[3];
        argv[0] = "/bin/dash";
        argv[1] = entry;
        argv[2] = 0;
        vga_puts("[GAME] hepu_exec /bin/dash ");
        vga_puts(entry);
        vga_puts("\n");
        rc = hepu_exec("/bin/dash", 2, argv);
    } else {
        const char *argv[2];
        argv[0] = entry;
        argv[1] = 0;
        vga_puts("[GAME] hepu_exec ");
        vga_puts(entry);
        vga_puts("\n");
        rc = hepu_exec(entry, 1, argv);
    }
    process64_kernel_exec_leave();
    }
    vga_puts("[GAME] session return rc=");
    vga_put_hex((uint64_t)(int64_t)rc);
    vga_puts("\n");
    /* G2: Xorg 异常残留兜底。HepuOS 的 exec 会换用户槽 PID，dash 的 `$!`
     * 仍指向 fork 子 pid，脚本 cleanup 里的 kill "$X_PID" 找不到 Xorg；
     * 而 Xorg 还占着 desk_fb_owner，hpdesk 的 present 会全部被跳过（黑屏 +
     * 残留光标）。session-x11 约定同一时刻只能有一个前台会话，桌面返回后
     * 仍占 fb owner 的进程必然是遗留 Xorg：直接终止并释放前台。 */
    if (desktop64_streq(runtime, "session-x11")) {
        extern int desk_fb_owner_pid(void);
        extern int user_process_kill(int pid);
        extern void desk_fb_owner_release(int pid);
        int stale_owner = desk_fb_owner_pid();
        if (stale_owner >= 0) {
            vga_puts("[GAME] leftover fb owner pid=");
            vga_put_hex((uint64_t)stale_owner);
            vga_puts(" -> terminating\n");
            int krc = user_process_kill(stale_owner);
            vga_puts("[GAME] leftover kill rc=");
            vga_put_hex((uint64_t)(int64_t)krc);
            vga_puts("\n");
            desk_fb_owner_release(stale_owner);
            vga_puts("[GAME] fb owner after release=");
            vga_put_hex((uint64_t)(int64_t)desk_fb_owner_pid());
            vga_puts("\n");
        }
    }
    if (gfx64_fb_mode_switched()) {
        int rr = gfx64_fb_mode_restore();
        vga_puts("[GAME] fb mode restore rc=");
        vga_put_hex((uint64_t)(int64_t)rr);
        vga_puts("\n");
    }
    keyboard64_flush();
    usb64_kbd_flush();
    hs_input_reset_after_session();
    hpdesk_external_session_end();
    vga_puts("[GAME] desktop restored\n");
    /* P2 性能基线：外部会话结束一次性汇总客机侧 SMP/线程/缺页统计。
     * ticks 为 1000Hz 的每核定时器计数；其余为累计诊断计数。 */
    {
        extern uint64_t smp_get_cpu_ticks(uint32_t cpu_id);
        extern uint64_t smp_ipi_ack_count(int cpu);
        extern uint64_t smp_ipi_dropped_count(void);
        extern uint64_t vmm64_tlb_shootdown_count(void);
        extern uint64_t vmm64_tlb_skipped_count(void);
        extern uint64_t process64_total_context_switches(void);
        extern int uthread_get_stats(int *total, int *active, int *last_parent, int *last_child);
        extern volatile uint64_t g_perf_user_demand_pf;
        extern volatile uint64_t g_perf_cow_pf;
        int ut_total = 0, ut_active = 0;
        uthread_get_stats(&ut_total, &ut_active, 0, 0);
        vga_puts("[SMPSTAT] ticks0="); vga_put_hex(smp_get_cpu_ticks(0));
        vga_puts(" ticks1="); vga_put_hex(smp_get_cpu_ticks(1));
        vga_puts(" ipi_ack0="); vga_put_hex(smp_ipi_ack_count(0));
        vga_puts(" ipi_ack1="); vga_put_hex(smp_ipi_ack_count(1));
        vga_puts(" ipi_drop="); vga_put_hex(smp_ipi_dropped_count());
        vga_puts(" tlb_sd="); vga_put_hex(vmm64_tlb_shootdown_count());
        vga_puts(" tlb_skip="); vga_put_hex(vmm64_tlb_skipped_count());
        vga_puts(" ctx_sw="); vga_put_hex(process64_total_context_switches());
        vga_puts(" ut_created="); vga_put_hex((uint64_t)ut_total);
        vga_puts(" ut_active="); vga_put_hex((uint64_t)ut_active);
        vga_puts(" pf_demand="); vga_put_hex(g_perf_user_demand_pf);
        vga_puts(" pf_cow="); vga_put_hex(g_perf_cow_pf);
        vga_puts("\n");
    }
    g_dbg_after_game_frames = 3;
    g_desktop64_bsp_pin = 1;
}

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

/* 桌面主循环：Hepu Desktop 事件循环（鼠标/键盘/渲染/点击） */
/* V0.59.25 主循环分段计时(见 [PROF] 的残差拆解) */
uint64_t g_cyc_net, g_cyc_dhcp, g_cyc_input, g_cyc_render_call, g_cyc_loop, g_loop_iters;
static inline uint64_t desktop64_rdtsc(void)
{
    uint32_t a, d;
    __asm__ volatile("rdtsc" : "=a"(a), "=d"(d));
    return ((uint64_t)d << 32) | a;
}

void desktop64_run(void)
{
    /* 进主循环前把 owner 身份钉住: 此后只有这个上下文能直接改桌面状态 */
    hpdesk_claim_owner();
    /* D-3 修复(初始化顺序) + 实测证据: 窗口管理器槽位必须先置成"空闲(id=-1)"
     * 再跑下面的自检。
     *
     * 根因(已由实测确认, 不再是猜测): 原来自检直接在 claim_owner 之后调
     * hs_window_create, 而槽位初始化是在 desktop64_init -> hpdesk_init 里做的。
     * BSS 里 windows[i].id 默认是 0, 而"空闲"的判据是 id < 0, 于是槽扫描一个
     * 空位都找不到, create 直接 return NULL —— 自检里 create_probe=0x0 就是
     * 这么来的。窗口系统本身没坏, 是初始化顺序错了: 在窗口表还是全 0 的状态
     * 下就试着建窗口。这里提前做一次(幂等, hpdesk_init 里还会再做一次), 让
     * 自检面对的是一个真实可用的窗口表, 而不是一个还没初始化的全局。
     *
     * 2026-11-17 64 位 UEFI/OVMF 实测(tag d3probe-2026-11-17, 串口
     * devrun/logs/d3probe-2026-11-17/ser64.log):
     *   [DESKOWN] owner slot=0x0 (dirty+zorder+focus armed)
     *   [WM] create owner-probe 200x120
     *   [DESKOWN] selftest PASS pass=00000003 reject=00000000 create_probe=00000001
     * 台账 D-3 旧描述(创建返回 0 被静默吞掉)已被此修复推翻。 */
    { extern void hs_window_manager_init(void); hs_window_manager_init(); }
    /* §5-2 第 2 步: z-order / 焦点准入守卫自检(创建/聚焦/销毁一个探针窗口),
     * 在 owner 已认领、主循环未开始的这一刻跑 —— 和 display_backend 等价自检同一位置。
     * 返回值必须被调用方感知: 失败时自检内部已打 FAIL 行 + fail_code, 这里再补
     * 一条调用方侧的显式失败行, 不允许自检返回 -1 被忽略。 */
    {
        extern int hpdesk_owner_guard_selftest(void);
        int st_rc = hpdesk_owner_guard_selftest();
        if (st_rc != 0) {
            vga_puts("[DESKOWN] owner-guard selftest FAILED rc=");
            { extern void vga_put_hex(uint64_t); vga_put_hex((uint64_t)(unsigned)st_rc); }
            vga_puts("\n");
            { extern void serial_puts(uint16_t, const char *);
              extern void serial_puthex(uint16_t, uint32_t);
              serial_puts(0x3F8, "[DESKOWN] owner-guard selftest FAILED rc=");
              serial_puthex(0x3F8, (uint32_t)(unsigned)st_rc);
              serial_puts(0x3F8, "\n"); }
        }
    }
    if (!desktop_initialized) {
        if (desktop64_init() != 0) {
            vga_puts("[DESKTOP64] Failed to initialize desktop\n");
            return;
        }
    }

    /* P3.6: USB 必须在 desk_start 之前初始化。
     * hpdesk_init 末尾会执行 /etc/hepushell/autostart.cmd，而 64 位取证镜像
     * 的 autostart 正是 `run /bin/udesk64.elf`；hepu_exec 是同步切入用户态，
     * 在用户桌面退出前不会返回。旧顺序把 usb64_init 放在 desk_start 之后，
     * 结果用户桌面整个生命周期里 XHCI/USB 键盘都没枚举，只有 8042 残留路径，
     * 真实 USB 键鼠事件到不了 ring3。把 USB 枚举前移，autostart 启动的用户
     * 桌面才能从第一帧起就有 USB 键盘队列。 */
    if (usb64_init() == 0) {
        vga_puts("[DESKTOP64] USB HID subsystem ready (pre-desktop)\n");
    }

    /* Hepu Desktop：启动即初始化 —— 但走注册表, 不再直接调 hpdesk_init。
     * desk_start 会把内置 hpdesk 注册进 desk_registry 并调它的 init,
     * 主循环随后只用 desk_tick() 取帧, 于是"可切换桌面"这条接口
     * 在 64 位也真的被用起来了(32 位在 init_sequence 里同样走它)。 */
    static int hpdesk_started = 0;
    if (!hpdesk_started) {
        extern int desk_start(uint32_t);
        extern uint32_t desk_scale_hint(void);
        int rc = desk_start(desk_scale_hint());
        hpdesk_started = 1;
        if (rc == 0)
            vga_puts("[DESKTOP64] Hepu Desktop started via desk_registry\n");
        else {
            vga_puts("[DESKTOP64] desk_start failed, rc=");
            { extern void vga_put_hex(uint64_t); vga_put_hex((uint64_t)(unsigned)rc); }
            vga_puts("\n");
        }
    }

#ifdef HEPU_ATA_HILBA_TEST
    /* OPEN-01 取证：在主盘(slave)上做高 LBA 写读回环，通过即关闭该条。 */
    {
        extern int ide64_selftest_high_lba(int drive, uint64_t n_lba, const uint32_t *lbas);
        static const uint32_t lbas[] = { 0u, 0x1000u, 0x20000u, 0x3FFFFu, 0x7F000u };
        ide64_selftest_high_lba(1, (uint64_t)(sizeof(lbas) / sizeof(lbas[0])), lbas);
    }
#endif

#ifdef HEPU_FS_STRESS
    /* SEC-18 大负载写入演练（默认不编译） */
    {
        extern void fs64_stress_run(int iters);
        fs64_stress_run(8);
    }
#endif

#ifdef HEPU_SEC19_PROBE
    /* SEC-19 端到端探测：真正跑一次 /bin/ps.elf —— 它的栈用量超过
     * 4KB，是 SEC-19 的原始复现程序。跑到 = 跨栈页正常；崩 = 会打 #PF
     * 现场。探测完照常进桌面主循环。 */
    {
        extern void vga_put_hex(uint64_t);
        static const char *const sec19_argv[] = { "/bin/ps.elf" };
        vga_puts("[SEC19] probe exec /bin/ps.elf\n");
        int pr = hepu_exec("/bin/ps.elf", 1, sec19_argv);
        vga_puts("[SEC19] probe done ret=");
        vga_put_hex((uint64_t)pr);
        vga_puts("\n");
    }
#endif









    vga_puts("[DESKTOP64] Desktop running with mouse support\n");

    /* V0.13.5: 统一输入层接管全部输入分发 (键盘/鼠标/滚轮, USB优先PS/2兜底) */
    hs_input_init(screen_width, screen_height);

    /* V0.13.8 P5.1: 丢弃 PS/2 键盘初始化噪声(误触 F2-F8 关面板), 主循环前清空 */
    {
        extern void keyboard64_flush(void);
        keyboard64_flush();
        /* USB 键盘队列同样清空(枚举报告噪声) */
        extern void usb64_kbd_flush(void);
        usb64_kbd_flush();
    }

    /* V0.55 P3-GUI: 首次启动 → 桌面内弹出图形化首启向导
     * (图形化不可用时由 kernel_main 走 oobe64_run 文本兜底) */
    {
        extern int auth64_is_configured(void);
        extern void hs_oobe_begin(void);
        extern int hpdesk_skip_oobe(void);
        /* V0.55.2: config.hsqml 的 UI.skip_oobe=1 时跳过欢迎引导 */
        if (!auth64_is_configured() && !hpdesk_skip_oobe()) hs_oobe_begin();
    }

    /* OPEN-06：事件循环即将进入，gui 服务才具备真实桌面后端。
     * services_start_boot 早于桌面初始化，启动期 gui 只能是 STUB。 */
    g_gui64_running = 1;
    g_gui64_heartbeat = 1;
    g_desktop64_bsp_pin = 1;
    {
        extern void services_gui_refresh(void);
        services_gui_refresh();
    }

    /* 事件循环
     * V0.56.1 性能修复：渲染限 60fps 并与输入轮询解耦。
     * 旧实现每轮都整屏合成 + gfx64_present() 全屏拷贝(1080p≈8MB)且无帧率上限，
     * 实际跑到数百 fps，把内存带宽/CPU 吃满，输入轮询被饿死 → 实机卡顿。 */
    uint64_t last_render_ms = 0;
    while (1) {
        extern uint64_t pit64_get_ms(void);
        uint64_t now = pit64_get_ms();
        g_gui64_heartbeat++;
        /* V0.59.25: 主循环分段计时 —— [PROF] 里那个 33937/帧的"真残差"一直是个黑盒,
         * 这里把它按轮拆成 网络/DHCP/输入/渲染 四段, 外加整轮总时长。
         * 目的不是精确归因, 而是先排除"某一轮 poll 偶发阻塞"这种可能。 */
        uint64_t __lp0 = desktop64_rdtsc();

        /* V0.13.9: 网络轮询 (网卡收发) */
        extern void net64_poll(void);
        { uint64_t __t = desktop64_rdtsc(); net64_poll(); g_cyc_net += desktop64_rdtsc() - __t; }

        /* V0.13.65: 自动 DHCP 联网 (启动后自动获取 IP, 不依赖 shell 命令) */
        extern int dhcp64_poll(void);
        { uint64_t __t = desktop64_rdtsc(); dhcp64_poll(); g_cyc_dhcp += desktop64_rdtsc() - __t; }

        /* OPEN-06: 服务监督节流节拍。退避到期的重试在主循环上下文执行；
         * 中断上下文不直接调 services_start（它会 vga/event_log/可能落盘）。 */
        { extern void services_monitor_poll(void); services_monitor_poll(); }

        /* OPEN-05: 非驻留 logd worker 周期触发。自有节流变量与时间基准，不改动
         * OPEN-06 节拍的间隔与语义。worker 是短命进程：hepu_exec 同步切态，其
         * exit(0) 后返回本循环；不做常驻 daemon（BSP 无可抢占用户调度，常驻会
         * 冻结桌面）。每 6 秒无条件跑一次，和 32 位 logd32_tick 对齐：logd 自己
         * 在没有新事件时静默退出，失败则下一周期自然重试；hepu_exec 只返回 PID，
         * 不能在这里用返回值判断落盘成败。 */
        {
            static uint64_t logd_last_ms = 0;
            if (now - logd_last_ms >= 6000) {
                logd_last_ms = now;
                static const char *const logd_argv[] = { "/bin/logd.elf" };
                int pr = hepu_exec_quiet("/bin/logd.elf", 1, logd_argv);
                if (pr < 0) vga_puts("[LOGD] spawn -> not found\n");
            }
        }

        /* V0.13.9: 天气真实数据拉取 (60 帧≈8s 后一次, 阻塞 ~1-3s)
         * V0.56.1: 原来只试一次, 网络(DHCP/DNS)没就绪就永久空白。改为失败重试,
         * 最多 6 次, 每次间隔 60 帧; 成功后不再请求。 */
        static int wx_tick = 0;
        static int wx_tries = 0;
        /* V0.58.3: 6 次 × 每次最多阻塞数秒 = 启动期累计卡顿近 20 秒。
         * 降到 3 次、间隔 300 帧, 累计阻塞控制在 10 秒内且分散。 */
        /* V0.59.15: 启动期不再自动拉天气。同步 HTTP 会把主循环堵住(每次最多 3 秒,
         * 还带重试), 表现为桌面启动一段时间内时钟与画面一起冻住。
         * 现在推迟到启动 60 秒后只试一次: 首屏完全不受影响, 顶栏天气卡片在这之前
         * 显示 "--" 占位(本来就有占位逻辑)。 */
        /* BUG-59：原实现只在 wx_tries < 1 时试一次，失败后 wx_tries++ 就永久放弃，
         * 网络晚一点就绪就再也没有天气。改为最多 6 次：首次 5000 轮后试，
         * 之后每次间隔 60000 轮。成功即停（wx_tries=6）。 */
        if (wx_tries < 6) {
            int wx_every = (wx_tries == 0) ? 5000 : 60000;
            if (++wx_tick >= wx_every) {
                wx_tick = 0;
                extern int hpdesk_fetch_weather(void);
                if (hpdesk_fetch_weather()) wx_tries = 6;
                else wx_tries++;
            }
        }

        { uint64_t __t = desktop64_rdtsc(); hs_input_poll(); g_cyc_input += desktop64_rdtsc() - __t; }

        /* SB-08 验收探针，默认关闭。
         * 当初用它证明 BSP/AP 两核各自在 FXSAVE 槽里保存浮点状态，验收已通过；
         * 但它是"每 5 帧跑一次浮点负载"的验收代码，不该常驻桌面主循环 ——
         * 每一帧都在给渲染路径加一份与产品功能无关的负载。
         * 复核 SB-08 时把下面的 0 改成 1，串口每 200 次探针打一行 [SB08]。 */
        if (0) {
            static int sbt = 0, sbc = 0;
            static uint32_t sb_ok = 0, sb_fail = 0;
            extern int sb08_fpu_probe(void);
            extern void vga_puts(const char *);
            extern void vga_put_hex(uint64_t);
            if (++sbt >= 5) {
                sbt = 0;
                if (sb08_fpu_probe()) sb_ok++; else sb_fail++;
                if (++sbc >= 200) {
                    sbc = 0;
                    vga_puts("[SB08] bsp load ok=");
                    vga_put_hex(sb_ok);
                    vga_puts(" fail=");
                    vga_put_hex(sb_fail);
                    vga_puts("\n");
                }
            }
        }

        /* V0.13.51: 内存压力周期检查 (每~100帧: 低内存时回收块缓存) */
        static int mp_tick = 0;
        if (++mp_tick >= 100) {
            mp_tick = 0;
            extern void mem_pressure_tick(void);
            mem_pressure_tick();
        }

        /* V0.57.0 / M2-09: 数据面板节拍 —— 每 ~500 轮检查一次。
         * 只有当动态数值真的在屏上（展开的灵动岛 / 可见任务管理器）才标脏；
         * 旧实现无条件 hpdesk_mark_dirty()，锁屏与静态桌面也被每 ~0.2s 全屏重绘，
         * 把空闲 hlt 和脏区快速路径的收益全部吃掉。 */
        {
            static int data_tick = 0;
            if (++data_tick >= 500) {
                data_tick = 0;
                extern int hpdesk_periodic_refresh_needed(void);
                if (hpdesk_periodic_refresh_needed())
                    hpdesk_mark_dirty();
            }
        }

        /* 渲染：仅每 ~16ms(≈60fps) 一次，输入/网络仍每轮处理保证低延迟 */
        if (now - last_render_ms >= 16) {
            last_render_ms = now;
            uint64_t __t = desktop64_rdtsc();
            hpdesk_deskstate_drain();   /* §5-2: 先消费跨核标脏请求, 再渲染 */
            /* 取帧走注册表: desk_tick() 内部调当前桌面的 frame。
             * 现在注册的就是 hpdesk, frame 等价于 hpdesk_render();
             * 换成别的桌面时这里不需要改。 */
            { extern int desk_tick(void);
              extern int g_dbg_after_game_frames;
              extern void vga_put_hex(uint64_t);
              if (g_dbg_after_game_frames > 0) {
                  g_dbg_after_game_frames--;
                  vga_puts("[GAME] desk_tick enter\n");
                  int drc = desk_tick();
                  vga_puts("[GAME] desk_tick done rc=");
                  vga_put_hex((uint64_t)(int64_t)drc);
                  vga_puts("\n");
              } else {
                  desk_tick();
              }
            }
            g_cyc_render_call += desktop64_rdtsc() - __t;
        }

        /* V0.13.7 P4: Hepu Desktop Dock/启动器图标点击的应用启动请求 */
        /* WM-03: 原子取走并清零。原来是「读 != 0 -> 处理 -> 写 0」三步，
         * 若在这个窗口里另一线程又写入一个新请求，会被后面的 =0 抹掉
         * （典型场景: 一个 tick 内连点两个图标，第二个请求凭空消失）。 */
        {
            int pend = __atomic_exchange_n(&g_pending_app, 0, __ATOMIC_ACQ_REL);
            if (pend != 0) {
                /* pend 已被取走并清零, 必须作为参数传给消费方;
                 * 若 handler 再回去读 g_pending_app, 读到的已是 0(HS_APP_NONE),
                 * 启动请求会被静默丢弃。 */
                hpdesk_handle_pending_app(pend);
                vga_puts("[DESKTOP64] Pending app request handled by Hepu Desktop\n");
                /* I2: 外部应用/游戏请求 -> 阻塞运行会话, 退出后恢复桌面 */
                {
                    char xid[32], xentry[160], xruntime[24];
                    if (hpdesk_take_external_launch(xid, sizeof(xid),
                                                    xentry, sizeof(xentry),
                                                    xruntime, sizeof(xruntime))) {
                        desktop64_run_external_session(xid, xentry, xruntime);
                        last_render_ms = 0;  /* 返回后立即重绘桌面 */
                    }
                }
            }
        }

        g_cyc_loop += desktop64_rdtsc() - __lp0;
        g_loop_iters++;
        /* 让出 CPU 等下一次中断(PIT 1kHz 兜底), 避免忙等 100% 占用。
         * V0.58.2: 显式开中断再 hlt —— 若之前走过 cli 路径, 单纯 hlt 会永久挂起。
         * 注意这是防御性加固: 实测主循环仍会在十余轮后停止推进(见 OPEN_BUGS
         * SEC-24), 与 cli 无关, 另案排查。 */
        asm volatile("sti; hlt");
    }
}
