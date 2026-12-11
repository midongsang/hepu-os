/* ============================================================================
 * desk_udesk.c —— 把 ring3 用户桌面注册成默认桌面
 *
 * 这里不画像素，只负责在 desk_start() 里把控制权交给 /bin/udesk*.elf。
 * 用户桌面自己通过 SYS_FB_DESC / SYS_FB_ACQUIRE 接管前台，窗口层在
 * user/apps/udesk32/udesk_wm.c 里，32/64 共用。
 *
 * 返回口径:
 *   hepu_exec 同步切入用户态；用户桌面退出后才返回。
 *   rc < 0 表示文件/加载失败，desk_runtime 会回退 hpdesk。
 *   rc > 0 表示用户桌面曾经启动过；此时不再回退，避免两个桌面同时抢前台。
 * ========================================================================== */

#include "desk_api.h"
#include <uproc.h>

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
#endif
    const char *argv[1] = { path };
    int rc = hepu_exec(path, 1, argv);
    if (rc < 0) return -1;
    return 0;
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
    "Hepu User Desktop",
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
