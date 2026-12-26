/* ============================================================================
 * HepuOS K0/K1 — libhepuui 客户端实现（64 位用户态）
 *
 * 客户端流程:
 *   IPC_QUEUE_CREATE -> 读 /desk.pid -> 发送 CONNECT(宽,高,标题)
 *   -> 等 WELCOME(win_id, shm_id, 尺寸) -> SYS_SHM_ATTACH 映射共享表面
 *   -> 本地绘制 -> COMMIT -> 轮询 EVENT(键鼠，窗口本地坐标)
 * ========================================================================== */
#include "ulib.h"
#include "hepu/desk.h"

static hdesk_ipc_msg_t g_rx __attribute__((aligned(4096)));

/* 默认主题 1（hpdesk 浅暖色），与 desk_shell 的 load_pal(1) 对齐。 */
hui_palette_t g_hui_pal = {
    0x001B3D46u, 0x00E8DFD0u, 0x00A87F42u, 0x00FAF6EEu,
    0x00E8DFD0u, 0x00C9B99Cu, 0x003D3226u, 0x008A7A66u,
    0x00EFE6D7u, 0x00DCC9A8u, 0x005A8C5Au, 0x00B24A3Cu,
    0x00EFE6D7u, 0x00FAF4EAu, 0x00F4EDE1u, 0x00F4EFE5u
};

void hui_theme_apply(int theme)
{
    if (theme == 2) {
        g_hui_pal = (hui_palette_t){
            0x0010161Bu, 0x00211F26u, 0x00C9A96Eu, 0x001F1D24u,
            0x002A2530u, 0x00463D4Fu, 0x00F0EBE0u, 0x00B0A6B8u,
            0x00332D3Bu, 0x00473E52u, 0x0058B070u, 0x00D05A4Au,
            0x00332D3Bu, 0x0024212Au, 0x002B2732u, 0x00242029u
        };
    } else if (theme == 3) {
        g_hui_pal = (hui_palette_t){
            0x00523A2Au, 0x00F0E0C7u, 0x00A56830u, 0x00FFF9F0u,
            0x00EAD9C0u, 0x00D0B38Bu, 0x00402D1Eu, 0x008E7358u,
            0x00EAD7BCu, 0x00D6B88Fu, 0x005A8C5Au, 0x00B24A3Cu,
            0x00EAD7BCu, 0x00FFF9F0u, 0x00F7EAD8u, 0x00F7EBD9u
        };
    } else {
        theme = 1;
        g_hui_pal = (hui_palette_t){
            0x001B3D46u, 0x00E8DFD0u, 0x00A87F42u, 0x00FAF6EEu,
            0x00E8DFD0u, 0x00C9B99Cu, 0x003D3226u, 0x008A7A66u,
            0x00EFE6D7u, 0x00DCC9A8u, 0x005A8C5Au, 0x00B24A3Cu,
            0x00EFE6D7u, 0x00FAF4EAu, 0x00F4EDE1u, 0x00F4EFE5u
        };
    }
    /* S3c-2a: 主题默认色板之后叠加自定义强调色/背景色与 AUTO 壁纸取色结果。 */
    hui_color_apply_palette(&g_hui_pal, theme);
}

int hui_theme_read(void)
{
    int fd = open("/data/k2_theme", 0);
    if (fd < 0) return 1;
    char c = 0;
    int n = read(fd, &c, 1);
    close(fd);
    if (n == 1 && c >= '1' && c <= '3') return c - '0';
    return 1;
}

void hui_theme_load(void)
{
    hui_theme_apply(hui_theme_read());
}

/* 供应用事件循环周期调用：主题或高级配色文件变化时应用新调色板并返回 1。 */
int hui_theme_poll(void)
{
    static int cur = -1;
    static int cur_accent = -1;
    static int cur_bg = -1;
    static uint32_t cur_auto = 0;
    int changed = 0;
    int t = hui_theme_read();
    hui_color_cfg_t cc;
    hui_color_cfg_load(&cc);
    uint32_t au = hui_color_read_auto();
    if (cur < 0) {
        cur = t;
        cur_accent = cc.accent;
        cur_bg = cc.bg;
        cur_auto = au;
    } else if (t != cur || cc.accent != cur_accent || cc.bg != cur_bg || au != cur_auto) {
        cur = t;
        cur_accent = cc.accent;
        cur_bg = cc.bg;
        cur_auto = au;
        hui_theme_apply(t);
        printf("[HEPUUI] theme changed=%d accent=%d bg=%d auto=0x%x\n",
               t, cc.accent, cc.bg, (unsigned)au);
        changed = 1;
    }
    /* S3b-4: 所有 _px 文案接口都跟随 /lang.conf；主题轮询顺带检测语言变化，
     * 任意内置应用无需各自增加代码即可在语言切换后重绘。 */
    if (hui_lang_poll()) {
        printf("[HEPUUI] language changed=%s\n", hui_lang_is_zh() ? "zh" : "en");
        changed = 1;
    }
    /* S3c-2c: /data/k2_uiscale 变化时本进程重绘（绘制原语自动按新倍率重排）。 */
    if (hui_ui_scale_poll()) {
        printf("[HEPUUI] ui_scale changed=%d%%\n", hui_ui_scale_get());
        changed = 1;
    }
    return changed;
}

static void msleep(uint32_t ms)
{
    syscall1(SYS_SLEEP, (uint64_t)ms);
}

static int read_desk_pid(void)
{
    for (int attempt = 0; attempt < 300; attempt++) {
        int fd = open(HDESK_PATH_PID, 0);
        if (fd < 0) fd = open(HDESK_PATH_PID_DATA, 0);
        if (fd >= 0) {
            char buf[32];
            int n = read(fd, buf, sizeof(buf) - 1);
            close(fd);
            if (n > 0) {
                buf[n] = 0;
                int pid = 0;
                int seen = 0;
                for (int i = 0; i < n; i++) {
                    if (buf[i] >= '0' && buf[i] <= '9') {
                        pid = pid * 10 + (buf[i] - '0');
                        seen = 1;
                    } else if (seen) {
                        break;
                    }
                }
                if (pid > 0) return pid;
            }
        }
        msleep(10);
    }
    return -1;
}

static int send_wire(int target, const hdesk_wire_t *w)
{
    int rc = (int)syscall4(SYS_IPC_SEND, (uint64_t)target, (uint64_t)w->type,
                           (uint64_t)(uintptr_t)w, sizeof(hdesk_wire_t));
    if (rc == 0) return 0;
    for (int i = 0; i < 40; i++) {
        msleep(5);
        rc = (int)syscall4(SYS_IPC_SEND, (uint64_t)target, (uint64_t)w->type,
                           (uint64_t)(uintptr_t)w, sizeof(hdesk_wire_t));
        if (rc == 0) return 0;
    }
    return -1;
}

static int g_caret_sent;
static int g_caret_act, g_caret_x, g_caret_y, g_caret_h;

int hdesk_connect(hdesk_t *d, int width, int height, const char *title)
{
    if (!d || width <= 0 || height <= 0) return -1;
    memset(d, 0, sizeof(*d));
    g_caret_sent = 0;
    /* S2b-3: ring3 UI 字体与 hpdesk 对齐，连接前加载 rootfs TTF。 */
    (void)hui_font_init();
    (void)hui_ui_scale_reload();
    d->pid = getpid();
    if ((int)syscall0(SYS_IPC_QUEUE_CREATE) < 0) {
        printf("[HEPUUI] FAIL ipc queue create\n");
        return -1;
    }
    int desk_pid = read_desk_pid();
    if (desk_pid <= 0) {
        printf("[HEPUUI] FAIL desk.pid not found\n");
        return -1;
    }
    d->desk_pid = desk_pid;

    hdesk_wire_t req;
    memset(&req, 0, sizeof(req));
    req.type = HDESK_MSG_CONNECT;
    req.width = (uint32_t)width;
    req.height = (uint32_t)height;
    req.stride = (uint32_t)width;
    if (title) strncpy(req.title, title, sizeof(req.title) - 1);
    if (send_wire(desk_pid, &req) != 0) {
        printf("[HEPUUI] FAIL connect send desk_pid=%d\n", desk_pid);
        return -1;
    }

    int got_welcome = 0;
    for (int attempt = 0; attempt < 600 && !got_welcome; attempt++) {
        int rc = (int)syscall1(SYS_IPC_RECV, (uint64_t)(uintptr_t)&g_rx);
        if (rc == 1) {
            if (g_rx.type == HDESK_MSG_WELCOME &&
                g_rx.sender_pid == (uint32_t)desk_pid &&
                g_rx.length >= sizeof(hdesk_wire_t)) {
                hdesk_wire_t w;
                memcpy(&w, g_rx.data, sizeof(w));
                if (w.width && w.height && w.shm_id) {
                    d->win_id = (int)w.win_id;
                    d->shm_id = (int)w.shm_id;
                    uint64_t va = syscall1(SYS_SHM_ATTACH, (uint64_t)w.shm_id);
                    if ((int64_t)va <= 0 || va > 0x00007FFFFFFFFFFFULL) {
                        printf("[HEPUUI] FAIL shm_attach id=%d rc=%x\n", w.shm_id,
                               (unsigned int)(uint32_t)va);
                        return -1;
                    }
                    d->surf.px = (uint32_t *)(uintptr_t)va;
                    d->surf.w = (int)w.width;
                    d->surf.h = (int)w.height;
                    d->surf.stride = (int)(w.stride ? w.stride : w.width);
                    d->connected = 1;
                    got_welcome = 1;
                }
            }
        } else if (rc < 0) {
            break;
        }
        if (!got_welcome) msleep(10);
    }
    if (!d->connected) {
        printf("[HEPUUI] FAIL timeout waiting WELCOME\n");
        return -1;
    }
    printf("[HEPUUI] CONNECTED pid=%d win=%d shm=%d surface=%dx%d\n",
           d->pid, d->win_id, d->shm_id, d->surf.w, d->surf.h);
    return 0;
}

int hdesk_set_resizable(hdesk_t *d, int on)
{
    if (!d || !d->connected) return -1;
    hdesk_wire_t w;
    memset(&w, 0, sizeof(w));
    w.type = HDESK_MSG_CAPS;
    w.win_id = (uint32_t)d->win_id;
    w.a = on ? (int)HDESK_CAP_RESIZE : 0;
    return send_wire(d->desk_pid, &w);
}

int hdesk_poll_event_ex(hdesk_t *d, int *kind, int *code, int *x, int *y, int *buttons,
                        char *text, int textcap)
{
    if (!d || !d->connected) return 0;
    for (int i = 0; i < 32; i++) {
        int rc = (int)syscall1(SYS_IPC_RECV, (uint64_t)(uintptr_t)&g_rx);
        if (rc != 1) return 0;
        if (g_rx.type != HDESK_MSG_EVENT || g_rx.length < sizeof(hdesk_wire_t))
            continue;
        hdesk_wire_t w;
        memcpy(&w, g_rx.data, sizeof(w));
        if ((int)w.win_id != d->win_id) continue;
        if ((int)w.a == HDESK_EV_RESIZE) {
            int nw = (int)w.c, nh = (int)w.d;
            if (nw < 1 || nh < 1) continue;
            /* 合成器在连接时为窗口分配了整屏上限缓冲，stride 保持分配时的值；
             * resize 只改变可见 w/h，绘制函数全部按 stride 寻址。 */
            if (nw > d->surf.stride) nw = d->surf.stride;
            d->surf.w = nw;
            d->surf.h = nh;
        }
        if (kind) *kind = (int)w.a;
        if (code) *code = (int)w.b;
        if (x) *x = (int)w.c;
        if (y) *y = (int)w.d;
        if (buttons) *buttons = (int)w.e;
        if (text && textcap > 0) {
            text[0] = 0;
            if ((int)w.a == HDESK_EV_TEXT) {
                int n = 0;
                while (n < (int)sizeof(w.title) - 1 && w.title[n] && n < textcap - 1) {
                    text[n] = w.title[n];
                    n++;
                }
                text[n] = 0;
            }
        }
        return 1;
    }
    return 0;
}

int hdesk_poll_event(hdesk_t *d, int *kind, int *code, int *x, int *y, int *buttons)
{
    return hdesk_poll_event_ex(d, kind, code, x, y, buttons, 0, 0);
}

int hdesk_set_text_caret(hdesk_t *d, int active, int x, int y, int h)
{
    if (!d || !d->connected) return -1;
    if (h < 8) h = 8;
    if (g_caret_sent && g_caret_act == active && g_caret_x == x &&
        g_caret_y == y && g_caret_h == h)
        return 0;
    hdesk_wire_t w;
    memset(&w, 0, sizeof(w));
    w.type = HDESK_MSG_TEXT_CARET;
    w.win_id = (uint32_t)d->win_id;
    w.a = active;
    w.b = x;
    w.c = y;
    w.d = h;
    if (send_wire(d->desk_pid, &w) != 0) return -1;
    g_caret_sent = 1;
    g_caret_act = active; g_caret_x = x; g_caret_y = y; g_caret_h = h;
    return 0;
}

int hdesk_commit(hdesk_t *d)
{
    if (!d || !d->connected) return -1;
    hdesk_wire_t w;
    memset(&w, 0, sizeof(w));
    w.type = HDESK_MSG_COMMIT;
    w.win_id = (uint32_t)d->win_id;
    w.a = 0;
    w.b = 0;
    w.c = d->surf.w;
    w.d = d->surf.h;
    w.width = (uint32_t)d->surf.w;
    w.height = (uint32_t)d->surf.h;
    return send_wire(d->desk_pid, &w);
}

int hdesk_close(hdesk_t *d)
{
    if (!d || !d->connected) return -1;
    hdesk_wire_t w;
    memset(&w, 0, sizeof(w));
    w.type = HDESK_MSG_CLOSE;
    w.win_id = (uint32_t)d->win_id;
    int rc = send_wire(d->desk_pid, &w);
    d->connected = 0;
    return rc;
}

void hdesk_fill_rect(hdesk_t *d, int x, int y, int w, int h, uint32_t color)
{
    if (d) hui_fill_rect(&d->surf, x, y, w, h, color);
}

void hdesk_draw_text(hdesk_t *d, int x, int y, const char *text, int scale, uint32_t color)
{
    if (d) hui_draw_text(&d->surf, x, y, text, scale, color);
}

void hdesk_draw_frame(hdesk_t *d, int x, int y, int w, int h, int t, uint32_t color)
{
    if (d) hui_draw_frame(&d->surf, x, y, w, h, t, color);
}

int hdesk_hit(int x, int y, int rx, int ry, int rw, int rh)
{
    return x >= rx && y >= ry && x < rx + rw && y < ry + rh;
}