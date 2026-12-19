/* ============================================================================
 * desk_runtime.c —— 桌面运行时的启动与驱动
 *
 * 主循环不再直接调用某个具体桌面的渲染函数, 而是:
 *     desk_start(scale)       启动当前选中的桌面(填表面 + 调它的 init)
 *     desk_tick()            画一帧(节流交给调用方, 见下)
 *
 * 为什么节流放在调用方:
 *   32 位主循环挂在 keyboard_getchar 的等待里(有 hlt, 频率由中断决定),
 *   64 位有自己的 16ms 主循环。两边的时间源不同, 在这一层写节流就必须
 *   引入架构分支, 反而破坏"共用"。调用方各按自己的时间源决定何时调。
 *
 * 32/64 共用, 只有一处依赖: desk_surface_get() 里的 gfx64_* 在图元层同形。
 * ========================================================================== */

#include "desk_api.h"

#ifndef HEPU_DESK_DEFAULT
#define HEPU_DESK_DEFAULT "hpdesk"
#endif


extern int desk_surface_get(desk_surface_t *s, uint32_t scale_pct);
extern int desk_register_hpdesk(void);
extern desk_backend_t *desk_hpdesk_backend(void);
extern int desk_register_udesk(void);
extern desk_backend_t *desk_udesk_backend(void);

static desk_surface_t g_surf;
static int            g_running = 0;
static int            g_user_desktop_attempted = 0;

/* hpdesk 回退时用来判断是否应该跳过 autostart，避免又把 udesk 拉起来。 */
int desk_user_desktop_attempted(void)
{
    return g_user_desktop_attempted;
}

desk_surface_t *desk_active_surface(void)
{
    return g_running ? &g_surf : 0;
}

/* --------------------------------------------------------------------------
 * 前台所有权 (KERNEL_SCOPE §5-4 附)
 *
 * 状态放这里而不是放 sys_fb.c, 原因很实际: sys_fb.c 只有 32 位有, 而 hpdesk.c
 * 是 32/64 共用 —— 把状态放 32 位专属文件里, 64 位编译 hpdesk 时就链接不到。
 *
 * 语义(四条见文档): 同一时刻只有一个 owner; 申请即接管; 不排队(冲突返回 -1);
 * owner 退出由内核强制回收, 不依赖用户态主动 release。
 * -1 表示前台在内核手里, 这是常态: 此时下面那行判断不会进, 绘制路径与以前逐字节一致。
 * ------------------------------------------------------------------------ */
static int g_fb_owner_pid = -1;

int  desk_fb_owner_pid(void)        { return g_fb_owner_pid; }
/* M2-03: 同一 pid 重复申请视为成功。SDL 的路径是先 FBIOPUT_VSCREENINFO
 * 切模式（这里就要抢前台，防止合成器按旧几何写新屏），再 mmap 拿显存；
 * 同一个进程两次 acquire 必须都成功，否则第二步会被自己挡成 EBUSY。 */
int  desk_fb_owner_acquire(int pid){ if (pid < 0) return -1; if (g_fb_owner_pid == pid) return 0; if (g_fb_owner_pid >= 0) return -1; g_fb_owner_pid = pid; return 0; }
void desk_fb_owner_release(int pid){ if (g_fb_owner_pid >= 0 && (pid < 0 || pid == g_fb_owner_pid)) g_fb_owner_pid = -1; }

/* 启动当前选中的桌面。返回:
 *   0  成功
 *  -1  表面不可用(没有帧缓冲 / 分辨率未知)
 *  -2  注册表里没有桌面
 *  -3  桌面自己的 init 失败
 */
int desk_start(uint32_t scale_pct)
{
    if (g_running) return 0;

    desk_backend_t *d = desk_current();
    if (!d) {
        /* 注册表还是空的 —— 把内置的 hpdesk 注册进去再取一次。
         * 这样上层不必关心"谁先注册", 拿到的一定是能用的桌面。 */
        /* 两套桌面都注册：64 位默认完整 hpdesk，32 位仍默认 ring3 udesk。
         *
         * 64 位默认之所以从 udesk 切回 hpdesk：udesk 的定位是“用户态能拿
         * LFB、能收输入、能持续提交像素”的最小验证闭环，不是完整桌面。
         * 发布镜像直接进 udesk 只会看到 HEPU USER DESKTOP 这个窗管壳，
         * 壁纸/Dock/Settings/应用都不在。完整 hpdesk 已经能在 64 位跑，
         * 就让它做默认；udesk 保留为 ring3 回归入口，用
         * `hepu.desk=udesk` 启动参数显式选择。
         *
         * 32 位反之：用户态桌面是 32 位的主线，hpdesk 继续做回退。
         */
        desk_register_udesk();
        desk_register_hpdesk();
#ifdef HEPU_DESK_DEMO
        /* 验证"可切换"用: 打开这个宏就多注册一套极简桌面, 并选它。 */
        { extern int desk_register_demo(void); desk_register_demo(); }
        desk_select("demo");
        desk_register_hpdesk();
#else
#ifdef __x86_64__
        {
            extern const char *bootopts_desk(void);
            const char *want = bootopts_desk();
            if (!want || !want[0]) want = HEPU_DESK_DEFAULT;
            if (desk_select(want) != 0) {
                /* 名字写错/后端缺失时回退完整桌面，保证仍能到桌面。 */
                if (desk_select("hpdesk") != 0) desk_select("udesk");
            }
        }
#else
        if (desk_select("udesk") != 0) desk_select("hpdesk");
#endif
#endif
        d = desk_current();
    }
    if (!d) return -2;

    if (desk_surface_get(&g_surf, scale_pct) != 0) return -1;

    /* 切桌面之前先把绘制状态归零。
     *
     * 为什么必须有这一步: gfx64 的绘制有两条隐藏状态 —— clip 区 和 离屏目标
     * (g_rt_buf/g_rt_ox/g_rt_oy)。它们不是"每个桌面自己的事", 而是全局的:
     * 上一个桌面如果停在 target_begin 里(画到某个窗口缓冲), 下一个桌面画的所有
     * 东西都会被 gfx64_fill_rect 夹进那个缓冲的坐标系。实测就是这样: 第二套
     * 桌面铺底只铺到 y=456, 下半屏纯黑, 因为全屏矩形被夹进 hpdesk 最后一个
     * 窗口的 456 行高缓冲里。
     * 归零放在运行时层而不是让每个桌面自己清 —— 否则"可切换"就成了
     * "每个实现都必须记得清上一家的烂摊子", 那不叫接口。 */
    g_surf.target_end(&g_surf);
    g_surf.clip_disable(&g_surf);

    /* 先进入运行态再调 init: 桌面实现内部要拿 surface 画第一帧(比如 hpdesk 在
     * init 里就要建自身控件), 如果 init 期间 desk_active_surface() 还是 0,
     * 它只能用全局 gfx64_* 兜底 —— 那等于解耦没做成。init 失败再回滚。 */
    g_running = 1;

    if (d == desk_udesk_backend())
        g_user_desktop_attempted = 1;

    if (d->init && d->init(&g_surf) != 0) {
        /* 用户桌面文件缺失或加载失败：切回内核 hpdesk，保证系统仍能到桌面。
         * hpdesk 的 autostart 会看到 g_user_desktop_attempted，跳过命令，
         * 否则测试镜像里的 `run /bin/udesk.elf` 会再次拉起用户桌面。 */
        if (d != desk_hpdesk_backend() && desk_select("hpdesk") == 0) {
            d = desk_current();
            /* 用户桌面退出时，它的 ring3 绘制目标/裁剪状态不能留给 hpdesk：
             * udesk 可能已经 target_begin 到自己的地址空间，进程退出后这个
             * 目标指针就失效了。切回 hpdesk 前把绘制状态归零，避免首帧被
             * 上一个桌面的裁剪区或离屏目标截断。 */
            g_surf.target_end(&g_surf);
            g_surf.clip_disable(&g_surf);
            if (d && d->init && d->init(&g_surf) == 0)
                return 0;
        }
        g_running = 0;
        return -3;
    }

    return 0;
}

/* 画一帧。返回桌面 frame 的返回值(通常 0), 未启动时返回 -1。 */
int desk_tick(void)
{
    if (!g_running) return -1;
    desk_backend_t *d = desk_current();
    if (!d || !d->frame) return -1;
    return d->frame(&g_surf);
}

/* 把事件交给当前桌面。返回 0 = 已被消费, 非 0 = 桌面不处理(调用方自行处理)。 */
int desk_dispatch(const desk_input_t *ev)
{
    if (!g_running || !ev) return 1;
    desk_backend_t *d = desk_current();
    if (!d || !d->event) return 1;
    return d->event(&g_surf, ev);
}

/* 带节流的取帧入口 —— 给"没有自己主循环"的调用方用。
 *
 * 32 位没有独立主循环: shell 在 sched/shell.c 里空转、键盘在 keyboard.c 里
 * 等输入。谁在那儿等, 谁就顺手驱动桌面, 但两边都不能每圈都画(一帧百万级周期)。
 * 节流放这里而不是各调用方自己写一遍, 是为了两个入口共用同一个 last_tick ——
 * 否则各算各的, 最坏情况会画出双倍帧。
 * 用 PIT tick 而不是 rdtsc: 32 位没校准过 TSC, PIT 是唯一可信时间源。
 * 16 tick(1kHz) ≈ 60fps。 */
int desk_tick_if_due(void)
{
    /* 用调用计数节流, 不用 PIT —— 32 位实测 PIT 中断没投递(pit_ticks 恒 0,
     * 串口里 [NET-TEST] diag tick=0 和 KUNIT 的 ticks>0 断言失败都是这个),
     * 拿 tick 算间隔会永远差 0 < 16, 一帧都不画, 桌面就钉在首帧上。
     * 计数节流不精确, 但"能刷新"比"精确但不刷新"重要得多。
     * 8 次一帧: shell 主循环本身不算空(要跑 softirq/net_poll), 8 是个保守值。 */
    static uint32_t n;
    if (!g_running) return -1;
#ifndef __x86_64__
    /* 32 位 shell 主循环只调 desk_tick_if_due，不经过 keyboard_getchar；
     * 鼠标泵若只挂在 s1_terminal_poll，shell 一旦停在 readline 之外的
     * 长命令里就再也轮询不到。这里每圈都泵一次，保证光标/Settings 可点。 */
    { extern void hpdesk32_poll_input(void); hpdesk32_poll_input(); }
#endif
    if ((++n & 7u) != 0) return 0;
    return desk_tick();
}

int desk_is_running(void)
{
    return g_running;
}
