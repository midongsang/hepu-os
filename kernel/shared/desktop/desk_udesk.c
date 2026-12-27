/* ============================================================================
 * desk_udesk.c —— 把 ring3 用户桌面注册成默认桌面
 *
 * 这里不画像素，只负责在 desk_start() 里把控制权交给 /bin/udesk*.elf。
 * 用户桌面自己通过 SYS_FB_DESC / SYS_FB_ACQUIRE 接管前台，窗口层在
 * user/apps/udesk32/udesk_wm.c 里，32/64 共用。
 *
 * 返回口径:
 *   hepu_exec 同步切入用户态；用户桌面退出后才返回。
 *   K2 起无论 rc<0（加载失败）还是用户桌面退出，都返回 -1；
 *   desk_runtime 不再回退 hpdesk，由 kernel_main 落到文本模式。
 * S4：这是 64 位唯一桌面后端（展示名 Hepu Desktop (hpdesk)）；注册名 "udesk"
 * 与二进制 /bin/udesk64.elf 作为稳定技术标识不变。
 * ========================================================================== */

#include "desk_api.h"
#include <uproc.h>

static int g_udesk_exec_active;

/* sys_exit 用：用户桌面是否正在 hepu_exec 里运行。桌面进程退出/崩溃时，
 * sys_exit 不能把它当成“普通用户程序退出”去启动 shell，而应回到
 * desk_udesk 的返回路径，由 desk_runtime 切 hpdesk。 */
int desk_udesk_exec_active(void)
{
    return g_udesk_exec_active;
}

static int ud_init(desk_surface_t *s)
{
    if (!s) return -1;

#ifdef __x86_64__
    const char *path = "/bin/udesk64.elf";
#else
    const char *path = "/bin/udesk.elf";
#endif
#ifndef __x86_64__
    /* 32 位 init_sequence 在 kernel_main 的 mouse_init 之前就进入桌面；
     * 这里必须先建 mouse_state 并打开 aux 数据流，否则 SYS_INPUT_POLL
     * 只能读到键盘，鼠标坐标永远停在 (160,100)。 */
    {
        extern void mouse_init(void);
        mouse_init();
    }
    /* smoke32 显式要求先跑 kunit：用户桌面进入 ring3 后 kernel_main
     * 不会再返回，放在 init_sequence 之后的那次调用永远到不了。 */
    {
        extern int kunit_requested(void);
        extern int kunit_autorun(void);
        if (kunit_requested()) kunit_autorun();
    }
#endif
    const char *argv[1] = { path };
    g_udesk_exec_active = 1;
    int rc = hepu_exec(path, 1, argv);
    g_udesk_exec_active = 0;
    if (rc < 0) return -1;
    /* hepu_exec 返回即表示用户桌面已经退出（正常退出或崩溃）。
     * 不能把 rc>0 当作“桌面仍在运行”，否则 runtime 会保持 g_running=1，
     * 屏幕停在最后一帧且再也回不到内核桌面。 */
    return -1;
}

static int ud_frame(desk_surface_t *s)
{
    (void)s;
    /* 用户桌面在自己的进程里持屏和绘制，内核不再合成。 */
    return 0;
}

static int ud_event(desk_surface_t *s, const desk_input_t *ev)
{
    (void)s; (void)ev;
    /* 输入由用户桌面通过 SYS_INPUT_POLL 自己取。 */
    return 1;
}

static void ud_fini(desk_surface_t *s)
{
    (void)s;
}

static desk_backend_t g_udesk_backend = {
    "udesk",
    "Hepu Desktop (hpdesk)",
    ud_init,
    ud_frame,
    ud_event,
    ud_fini
};

desk_backend_t *desk_udesk_backend(void)
{
    return &g_udesk_backend;
}

/* 幂等注册。 */
int desk_register_udesk(void)
{
    for (int i = 0; i < desk_count(); i++) {
        if (desk_at(i) == &g_udesk_backend) return 0;
    }
    return desk_register(&g_udesk_backend);
}
