/* ============================================================================
 * HepuOS K2.0 — 64 位用户态桌面 shell（ring3 compositor + launcher + WM）
 *
 * 边界:
 *   - 本进程是唯一 framebuffer 前台 owner，独占 SYS_FB_* 与 SYS_INPUT_POLL；
 *   - 应用只通过 IPC 控制消息 + SHM 共享窗口表面绘图，不接触 LFB/输入端口；
 *   - 启动器在拿 framebuffer 之前 fork 出来，应用由它 fork+exec，避免继承
 *     compositor 的 LFB 映射；
 *   - 多窗口（最多 6 个）：点击聚焦/抬升、拖标题栏移动、标题栏 X 关闭、
 *     键盘事件只发给最上层窗口；ESC 关闭聚焦窗口，Dock 的 EXIT 退出桌面。
 *
 * 这是桌面迁出内核的第一阶段（K2.0）：先让「桌面壳 + 窗口管理 + 应用启动」
 * 完整跑在用户态，默认发布桌面仍保留 hpdesk 直到 K2.2 完成应用与系统服务
 * 对接；测试构建用 DESK_DEFAULT=udesk 选中本程序（/bin/udesk64.elf）。
 * ========================================================================== */
#include "ulib.h"
#include "hepu/desk.h"
#include "input_uapi.h"

typedef struct {
    uint64_t phys;
    uint32_t width, height, pitch, bpp, format, flags;
} hepu_fb_desc_t;

#define HEPU_FB_FLAG_DOUBLE_BUFFERED 0x1u
#define HEPU_FB_FLAG_ACQUIRE_32BPP    0x2u
#define O_WRONLY 1
#define O_CREAT  0x40

#define MAX_WINS       6
#define TOPBAR_H       40
#define DOCK_H         58
#define LAUNCH_CMD_MAX 128

typedef struct {
    int used;
    int win_id;
    int app_pid;
    int w, h, x, y;
    int shm_id;
    uint32_t *px;
    char title[48];
    int frames;
} shell_win_t;

static volatile uint32_t *g_fb;
static uint32_t g_fw, g_fh, g_fstride;
static hui_surf_t g_surf;
static shell_win_t g_wins[MAX_WINS];
static int g_nwin;
static int g_next_win_id = 1;
static int g_drag_id;
static int g_drag_dx, g_drag_dy;
static int g_cursor_x = -1, g_cursor_y = -1;
static uint32_t g_prev_buttons;
static int g_redraw;
static int g_quit;
static hdesk_ipc_msg_t g_rx __attribute__((aligned(4096)));
static int g_fd_launch = -1;

static void msleep(uint32_t ms) { syscall1(SYS_SLEEP, (uint64_t)ms); }

static void append_str(char *dst, int *pos, int max, const char *s)
{
    while (s && *s && *pos < max - 1) dst[(*pos)++] = *s++;
    dst[*pos] = 0;
}

static void append_int(char *dst, int *pos, int max, int v)
{
    char b[16];
    itoa(v, b, 10);
    append_str(dst, pos, max, b);
}

static void write_small_file(const char *path, const char *s)
{
    syscall1(SYS_UNLINK, (uint64_t)(uintptr_t)path);
    int fd = open(path, O_WRONLY | O_CREAT);
    if (fd < 0) return;
    write(fd, s, strlen(s));
    close(fd);
}

static void publish_pid(void)
{
    char buf[16];
    itoa(getpid(), buf, 10);
    write_small_file(HDESK_PATH_PID, buf);
    write_small_file(HDESK_PATH_PID_DATA, buf);
}

/* -------------------------------------------------------------------------
 * 启动器：在 FB_ACQUIRE 之前 fork，不持有 LFB；父进程通过管道发路径，
 * 启动器 fork+exec 出真正 GUI 应用。应用不继承 compositor 的 LFB 映射。
 * ----------------------------------------------------------------------- */
static void launcher_loop(int rfd)
{
    /* 非阻塞读 + 周期 waitpid 回收：启动器每 fork 一个 GUI 应用都要收尸，
     * 否则反复开关窗口会在启动器下累积僵尸进程。空管道返回 EAGAIN，
     * 写端关闭（桌面退出）才返回 0。 */
    (void)syscall3(SYS_FCNTL, (uint64_t)rfd, 4, 0x800);
    for (;;) {
        int wst = 0;
        while (waitpid(-1, &wst, 1) > 0) { }
        unsigned char len = 0;
        int n = read(rfd, &len, 1);
        if (n < 0) {
            msleep(5);
            continue;
        }
        if (n == 0) exit(0);
        if (len == 0 || len >= LAUNCH_CMD_MAX) continue;
        char path[LAUNCH_CMD_MAX];
        int got = 0;
        while (got < (int)len) {
            int r = read(rfd, path + got, (size_t)((int)len - got));
            if (r <= 0) break;
            got += r;
        }
        if (got != (int)len) continue;
        path[len] = 0;
        int pid = fork();
        if (pid < 0) {
            printf("[DESK-SHELL] FAIL launcher fork target=%s\n", path);
            continue;
        }
        if (pid == 0) {
            char *argv[2];
            char *envp[1];
            argv[0] = path;
            argv[1] = 0;
            envp[0] = 0;
            execve(path, argv, envp);
            printf("[DESK-SHELL] FAIL execve %s\n", path);
            exit(127);
        }
        printf("[DESK-SHELL] launch pid=%d target=%s\n", pid, path);
    }
}

static int spawn_launcher(void)
{
    int fds[2];
    memset(fds, 0, sizeof(fds));
    if ((int)syscall1(SYS_PIPE, (uint64_t)(uintptr_t)fds) != 0
        || fds[0] < 3 || fds[1] < 3) {
        printf("[DESK-SHELL] FAIL pipe for launcher\n");
        return -1;
    }
    int pid = fork();
    if (pid < 0) {
        close(fds[0]);
        close(fds[1]);
        printf("[DESK-SHELL] FAIL fork launcher\n");
        return -1;
    }
    if (pid == 0) {
        close(fds[1]);
        launcher_loop(fds[0]);
        exit(0);
    }
    close(fds[0]);
    g_fd_launch = fds[1];
    printf("[DESK-SHELL] launcher pid=%d\n", pid);
    return pid;
}

static void launch_app(const char *path)
{
    if (g_fd_launch < 0 || !path || !path[0]) return;
    int len = (int)strlen(path);
    if (len <= 0 || len >= LAUNCH_CMD_MAX) return;
    unsigned char l = (unsigned char)len;
    write(g_fd_launch, &l, 1);
    write(g_fd_launch, path, (size_t)len);
    printf("[DESK-SHELL] launch request %s\n", path);
}

/* -------------------------------------------------------------------------
 * 窗口表：0 是底层，g_nwin-1 是最上层（聚焦窗口）。
 * ----------------------------------------------------------------------- */
static int find_win_by_pid(int pid)
{
    for (int i = 0; i < g_nwin; i++)
        if (g_wins[i].app_pid == pid) return i;
    return -1;
}

static int find_win_by_id(int id)
{
    for (int i = 0; i < g_nwin; i++)
        if (g_wins[i].win_id == id) return i;
    return -1;
}

static void raise_win(int idx)
{
    if (idx < 0 || idx >= g_nwin || idx == g_nwin - 1) return;
    shell_win_t t = g_wins[idx];
    for (int i = idx; i < g_nwin - 1; i++) g_wins[i] = g_wins[i + 1];
    g_wins[g_nwin - 1] = t;
}

static void remove_win(int idx)
{
    if (idx < 0 || idx >= g_nwin) return;
    int removed_id = g_wins[idx].win_id;
    int shm_id = g_wins[idx].shm_id;
    if (shm_id > 0) (void)syscall1(SYS_SHM_RELEASE, (uint64_t)shm_id);
    for (int i = idx; i < g_nwin - 1; i++) g_wins[i] = g_wins[i + 1];
    g_nwin--;
    memset(&g_wins[g_nwin], 0, sizeof(g_wins[g_nwin]));
    if (g_drag_id == removed_id) g_drag_id = 0;
    g_redraw = 1;
}

static int win_contains(const shell_win_t *w, int x, int y)
{
    return w && w->used && x >= w->x && y >= w->y &&
           x < w->x + w->w && y < w->y + w->h + HDESK_TITLE_H;
}

static int hit_window(int x, int y)
{
    for (int i = g_nwin - 1; i >= 0; i--)
        if (win_contains(&g_wins[i], x, y)) return i;
    return -1;
}

static void clamp_win(shell_win_t *w)
{
    int max_x = (int)g_fw - w->w - 8;
    int max_y = (int)g_fh - DOCK_H - (w->h + HDESK_TITLE_H) - 8;
    if (max_x < 8) max_x = 8;
    if (max_y < TOPBAR_H + 4) max_y = TOPBAR_H + 4;
    if (w->x < 8) w->x = 8;
    if (w->x > max_x) w->x = max_x;
    if (w->y < TOPBAR_H + 4) w->y = TOPBAR_H + 4;
    if (w->y > max_y) w->y = max_y;
}

/* Dock 三个按钮：0=CALC 1=HELLO 2=EXIT */
static void dock_metrics(int *sx, int *sy, int *sw, int *sh)
{
    int tw = 110, th = 34, gap = 8;
    int total = 3 * tw + 2 * gap;
    int bx = ((int)g_fw - total) / 2;
    int by = (int)g_fh - 48;
    if (sx) *sx = bx;
    if (sy) *sy = by;
    if (sw) *sw = tw;
    if (sh) *sh = th;
}

static int hit_dock(int x, int y)
{
    int sx, sy, tw, th;
    dock_metrics(&sx, &sy, &tw, &th);
    for (int i = 0; i < 3; i++) {
        int bx = sx + i * (tw + 8);
        if (x >= bx && x < bx + tw && y >= sy && y < sy + th) return i;
    }
    return -1;
}

/* -------------------------------------------------------------------------
 * IPC
 * ----------------------------------------------------------------------- */
static int send_wire(int target, const hdesk_wire_t *w)
{
    int rc = (int)syscall4(SYS_IPC_SEND, (uint64_t)target, (uint64_t)w->type,
                           (uint64_t)(uintptr_t)w, sizeof(hdesk_wire_t));
    if (rc == 0) return 0;
    for (int i = 0; i < 20; i++) {
        msleep(2);
        rc = (int)syscall4(SYS_IPC_SEND, (uint64_t)target, (uint64_t)w->type,
                           (uint64_t)(uintptr_t)w, sizeof(hdesk_wire_t));
        if (rc == 0) return 0;
    }
    return -1;
}

static void send_event_to_win(shell_win_t *w, int kind, int code,
                              int x, int y, int buttons)
{
    if (!w || !w->used || w->app_pid <= 0) return;
    hdesk_wire_t m;
    memset(&m, 0, sizeof(m));
    m.type = HDESK_MSG_EVENT;
    m.win_id = (uint32_t)w->win_id;
    m.a = kind;
    m.b = code;
    m.c = x;
    m.d = y;
    m.e = buttons;
    /* 事件可丢弃但尽量发：队列满时重试 4 次，不阻塞合成主循环太久 */
    for (int i = 0; i < 4; i++) {
        int rc = (int)syscall4(SYS_IPC_SEND, (uint64_t)w->app_pid,
                               (uint64_t)HDESK_MSG_EVENT,
                               (uint64_t)(uintptr_t)&m, sizeof(m));
        if (rc == 0) return;
    }
}

static void handle_connect(int sender, const hdesk_wire_t *req)
{
    if (find_win_by_pid(sender) >= 0) {
        printf("[DESK-SHELL] reject duplicate CONNECT pid=%d\n", sender);
        return;
    }
    if (g_nwin >= MAX_WINS) {
        printf("[DESK-SHELL] reject CONNECT pid=%d (window table full)\n", sender);
        return;
    }
    int w = (int)req->width, h = (int)req->height;
    if (w < 80) w = 80;
    if (h < 60) h = 60;
    int max_w = (int)g_fw - 24;
    int max_h = (int)g_fh - DOCK_H - TOPBAR_H - 32;
    if (max_w > 800) max_w = 800;
    if (max_h > 600) max_h = 600;
    if (w > max_w) w = max_w;
    if (h > max_h) h = max_h;
    uint64_t bytes = (uint64_t)w * (uint64_t)h * 4ULL;
    if (bytes > 512ULL * 4096ULL) {
        printf("[DESK-SHELL] reject CONNECT size too large %dx%d\n", w, h);
        return;
    }
    int shm_id = (int)syscall1(SYS_SHM_CREATE, bytes);
    if (shm_id <= 0) {
        printf("[DESK-SHELL] FAIL shm_create bytes=%d pid=%d\n", (int)bytes, sender);
        return;
    }
    uint64_t va = syscall1(SYS_SHM_ATTACH, (uint64_t)shm_id);
    if ((int64_t)va <= 0 || va > 0x00007FFFFFFFFFFFULL) {
        printf("[DESK-SHELL] FAIL shm_attach id=%d\n", shm_id);
        (void)syscall1(SYS_SHM_RELEASE, (uint64_t)shm_id);
        return;
    }

    int idx = g_nwin;
    shell_win_t *win = &g_wins[idx];
    memset(win, 0, sizeof(*win));
    win->used = 1;
    win->win_id = g_next_win_id++;
    if (g_next_win_id <= 0) g_next_win_id = 1;
    win->app_pid = sender;
    win->w = w;
    win->h = h;
    win->shm_id = shm_id;
    win->px = (uint32_t *)(uintptr_t)va;
    strncpy(win->title, req->title, sizeof(win->title) - 1);
    win->title[sizeof(win->title) - 1] = 0;

    /* 层叠摆放，避免新窗口完全压住旧窗口 */
    int slot = idx % 3;
    win->x = ((int)g_fw - w) / 2 - 90 + slot * 70;
    win->y = 76 + slot * 44;
    clamp_win(win);
    g_nwin++;
    g_redraw = 1;

    hdesk_wire_t welcome;
    memset(&welcome, 0, sizeof(welcome));
    welcome.type = HDESK_MSG_WELCOME;
    welcome.win_id = (uint32_t)win->win_id;
    welcome.width = (uint32_t)w;
    welcome.height = (uint32_t)h;
    welcome.stride = (uint32_t)w;
    welcome.shm_id = (uint32_t)shm_id;
    if (send_wire(sender, &welcome) != 0)
        printf("[DESK-SHELL] FAIL send WELCOME pid=%d\n", sender);
    printf("[DESK-SHELL] CONNECT app_pid=%d win=%d shm=%d size=%dx%d count=%d\n",
           sender, win->win_id, shm_id, w, h, g_nwin);
}

static void process_messages(void)
{
    for (int i = 0; i < 24; i++) {
        int rc = (int)syscall1(SYS_IPC_RECV, (uint64_t)(uintptr_t)&g_rx);
        if (rc != 1) break;
        if (g_rx.length < sizeof(hdesk_wire_t)) continue;
        hdesk_wire_t m;
        memcpy(&m, g_rx.data, sizeof(m));
        if (m.type == HDESK_MSG_CONNECT && g_rx.type == HDESK_MSG_CONNECT) {
            handle_connect((int)g_rx.sender_pid, &m);
        } else if (m.type == HDESK_MSG_COMMIT) {
            int idx = find_win_by_pid((int)g_rx.sender_pid);
            if (idx < 0) continue;
            g_wins[idx].frames++;
            if (g_wins[idx].frames == 1)
                printf("[DESK-SHELL] COMMIT first frame app_pid=%d win=%d\n",
                       g_rx.sender_pid, g_wins[idx].win_id);
            g_redraw = 1;
        } else if (m.type == HDESK_MSG_CLOSE) {
            int idx = find_win_by_pid((int)g_rx.sender_pid);
            if (idx < 0) continue;
            printf("[DESK-SHELL] CLOSE app_pid=%d win=%d frames=%d remaining=%d\n",
                   g_rx.sender_pid, g_wins[idx].win_id, g_wins[idx].frames,
                   g_nwin - 1);
            remove_win(idx);
        }
    }
}

/* -------------------------------------------------------------------------
 * 输入
 * ----------------------------------------------------------------------- */
static void handle_input(void)
{
    static int first_poll = 1;
    input_uapi_event_t ev;
    /* 每轮最多取 8 条，避免高事件率把合成主循环卡在输入泵里。
     * force 只在第一次 poll 传 1：sys_input64_poll 的 force=1 会无条件
     * 生成一条鼠标事件，每轮都传会把主循环变成持续重绘。 */
    for (int i = 0; i < 8; i++) {
        int force = first_poll;
        first_poll = 0;
        uint64_t n = syscall2(SYS_INPUT_POLL, (uint64_t)(uintptr_t)&ev,
                              (uint64_t)force);
        if ((int64_t)n != 1) break;
        if (ev.type == INPUT_UAPI_KEY) {
            if (g_nwin > 0) {
                send_event_to_win(&g_wins[g_nwin - 1], HDESK_EV_KEY,
                                  (int)ev.code, 0, 0, (int)ev.buttons);
                g_redraw = 1;
            } else if (ev.code == 27) {
                printf("[DESK-SHELL] ESC on empty desktop, logout\n");
                g_quit = 1;
            }
        } else if (ev.type == INPUT_UAPI_MOUSE) {
            g_cursor_x = ev.x;
            g_cursor_y = ev.y;
            int down = (ev.buttons & 1u) && !(g_prev_buttons & 1u);
            int up = !(ev.buttons & 1u) && (g_prev_buttons & 1u);
            g_prev_buttons = ev.buttons;

            /* 拖拽中：只移动窗口，不把拖拽事件转发给应用 */
            if (g_drag_id > 0 && (ev.buttons & 1u)) {
                int di = find_win_by_id(g_drag_id);
                if (di >= 0) {
                    g_wins[di].x = ev.x - g_drag_dx;
                    g_wins[di].y = ev.y - g_drag_dy;
                    clamp_win(&g_wins[di]);
                }
                g_redraw = 1;
                continue;
            }
            if (up) g_drag_id = 0;

            if (down) {
                int tile = hit_dock(ev.x, ev.y);
                if (tile >= 0) {
                    if (tile == 0) launch_app("/bin/calculator_gui.elf");
                    else if (tile == 1) launch_app("/bin/hello-gui.elf");
                    else {
                        printf("[DESK-SHELL] dock EXIT clicked\n");
                        g_quit = 1;
                    }
                    g_redraw = 1;
                    continue;
                }
                int idx = hit_window(ev.x, ev.y);
                if (idx >= 0) {
                    raise_win(idx);
                    idx = g_nwin - 1;
                    shell_win_t *w = &g_wins[idx];
                    if (ev.x >= w->x + w->w - 28 && ev.x < w->x + w->w - 8 &&
                        ev.y >= w->y + 4 && ev.y < w->y + 24) {
                        printf("[DESK-SHELL] title close clicked win=%d\n", w->win_id);
                        send_event_to_win(w, HDESK_EV_KEY, 27, 0, 0, 0);
                        g_redraw = 1;
                        continue;
                    }
                    if (ev.y < w->y + HDESK_TITLE_H) {
                        g_drag_id = w->win_id;
                        g_drag_dx = ev.x - w->x;
                        g_drag_dy = ev.y - w->y;
                        g_redraw = 1;
                        continue;
                    }
                }
            }

            if (g_nwin > 0) {
                /* 只把内容区点击/移动/释放交给最上层窗口；坐标转为窗口局部坐标，
                 * 窗口外的负坐标由应用自己用 hdesk_hit 过滤。 */
                shell_win_t *w = &g_wins[g_nwin - 1];
                int lx = ev.x - w->x;
                int ly = ev.y - (w->y + HDESK_TITLE_H);
                send_event_to_win(w, HDESK_EV_MOUSE, 0, lx, ly, (int)ev.buttons);
            }
            g_redraw = 1;
        }
    }
}

/* -------------------------------------------------------------------------
 * 合成与绘制
 * ----------------------------------------------------------------------- */
static void draw_cursor(void)
{
    if (g_cursor_x < 0 || g_cursor_y < 0) return;
    int x = g_cursor_x, y = g_cursor_y;
    for (int yy = 0; yy < 10; yy++) {
        for (int xx = 0; xx < 10; xx++) {
            int border = (xx == 0 || xx == 9 || yy == 0 || yy == 9);
            int cross = (xx == 4 || xx == 5 || yy == 4 || yy == 5);
            uint32_t c = border ? HUI_COLOR_CURSOR :
                         (cross ? HUI_COLOR_CURSOR2 : HUI_COLOR_CURSOR);
            hui_fill_rect(&g_surf, x + xx + 1, y + yy + 1, 1, 1, c);
        }
    }
}

static void draw_dock(void)
{
    int sx, sy, tw, th;
    dock_metrics(&sx, &sy, &tw, &th);
    int bar_x = sx - 12, bar_y = sy - 10;
    int bar_w = 3 * tw + 2 * 8 + 24, bar_h = 52;
    hui_fill_rect(&g_surf, bar_x + 4, bar_y + 5, bar_w, bar_h, 0x00080C14u);
    hui_fill_rect(&g_surf, bar_x, bar_y, bar_w, bar_h, 0x00202834u);
    hui_draw_frame(&g_surf, bar_x, bar_y, bar_w, bar_h, 2, HUI_COLOR_BORDER);

    const char *labels[3] = {"CALC", "HELLO", "EXIT"};
    for (int i = 0; i < 3; i++) {
        int bx = sx + i * (tw + 8), by = sy;
        int hot = g_cursor_x >= bx && g_cursor_x < bx + tw &&
                  g_cursor_y >= by && g_cursor_y < by + th;
        uint32_t fill = (i == 2) ? (hot ? 0x00804040u : 0x00503030u)
                                 : (hot ? HUI_COLOR_BTN_HOT : HUI_COLOR_BTN);
        hui_fill_rect(&g_surf, bx, by, tw, th, fill);
        hui_draw_frame(&g_surf, bx, by, tw, th, 2, HUI_COLOR_BORDER);
        hui_draw_text_center(&g_surf, bx, by + 9, tw, labels[i], 2,
                             HUI_COLOR_TEXT);
    }
}

static void draw_background(void)
{
    hui_fill_rect(&g_surf, 0, 0, (int)g_fw, (int)g_fh, 0x00101828u);
    /* 简洁的纵向渐变/色带，而不是纯色 */
    for (int i = 0; i < 6; i++) {
        uint32_t c = 0x00142030u + (uint32_t)(i * 0x00010202u);
        hui_fill_rect(&g_surf, 0, 120 + i * 88, (int)g_fw, 88, c);
    }
    hui_fill_rect(&g_surf, 0, 0, (int)g_fw, TOPBAR_H, HUI_COLOR_TOPBAR);
    hui_fill_rect(&g_surf, 0, TOPBAR_H, (int)g_fw, 2, HUI_COLOR_ACCENT);
    hui_draw_text(&g_surf, 18, 12, "HEPU DESKTOP", 2, HUI_COLOR_TEXT);
    hui_draw_text(&g_surf, 190, 14, "64-BIT RING3 SHELL", 2, HUI_COLOR_MUTED);

    char right[96];
    int pos = 0;
    append_str(right, &pos, sizeof(right), "WINDOWS ");
    append_int(right, &pos, sizeof(right), g_nwin);
    append_str(right, &pos, sizeof(right), " / MAX ");
    append_int(right, &pos, sizeof(right), MAX_WINS);
    hui_draw_text(&g_surf, (int)g_fw - 232, 14, right, 2, HUI_COLOR_ACCENT);

    if (g_nwin == 0) {
        hui_draw_text(&g_surf, 80, 190, "USERSPACE DESKTOP", 3, HUI_COLOR_TEXT);
        hui_draw_text(&g_surf, 80, 244, "CLICK DOCK TO LAUNCH APPS", 2, HUI_COLOR_MUTED);
        hui_draw_text(&g_surf, 80, 280, "CALC / HELLO OPEN AS SEPARATE PROCESSES", 2, HUI_COLOR_MUTED);
        hui_draw_text(&g_surf, 80, 316, "WINDOWS USE IPC + SHARED SURFACES", 2, HUI_COLOR_MUTED);
    }
}

static void blit_window(shell_win_t *w)
{
    if (!w->px) return;
    uint32_t *dst = g_surf.px;
    const uint32_t *src = w->px;
    int sx = w->x, sy = w->y + HDESK_TITLE_H;
    for (int yy = 0; yy < w->h; yy++) {
        int dy = sy + yy;
        if (dy < TOPBAR_H || dy >= (int)g_fh - DOCK_H) continue;
        uint32_t *drow = dst + (uint32_t)dy * (uint32_t)g_surf.stride;
        const uint32_t *srow = src + (uint32_t)yy * (uint32_t)w->w;
        for (int xx = 0; xx < w->w; xx++) {
            int dx = sx + xx;
            if (dx < 0 || dx >= (int)g_fw) continue;
            drow[dx] = srow[xx];
        }
    }
}

static void draw_one_window(shell_win_t *w, int focused)
{
    int ox = w->x, oy = w->y;
    int ow = w->w, oh = w->h + HDESK_TITLE_H;
    hui_fill_rect(&g_surf, ox + 6, oy + 8, ow, oh, 0x00080C14u);
    hui_fill_rect(&g_surf, ox, oy, ow, oh, HUI_COLOR_WINDOW);
    hui_fill_rect(&g_surf, ox, oy, ow, HDESK_TITLE_H,
                  focused ? HUI_COLOR_TITLE : 0x003A342Cu);
    hui_fill_rect(&g_surf, ox, oy + HDESK_TITLE_H, ow, 2,
                  focused ? HUI_COLOR_ACCENT : HUI_COLOR_BORDER);
    hui_draw_frame(&g_surf, ox, oy, ow, oh, 2,
                   focused ? HUI_COLOR_BORDER : 0x00605040u);
    hui_draw_text(&g_surf, ox + 10, oy + 8,
                  w->title[0] ? w->title : "APP", 2,
                  focused ? HUI_COLOR_TEXT : HUI_COLOR_MUTED);

    int bx = ox + ow - 26, by = oy + 4;
    int hot = g_cursor_x >= bx && g_cursor_x < bx + 20 &&
              g_cursor_y >= by && g_cursor_y < by + 20;
    hui_fill_rect(&g_surf, bx, by, 20, 20, hot ? 0x00E06060u : HUI_COLOR_ERR);
    hui_draw_text(&g_surf, bx + 4, by + 3, "X", 2, HUI_COLOR_TEXT);

    blit_window(w);
}

static void draw_frame(void)
{
    draw_background();
    for (int i = 0; i < g_nwin; i++)
        draw_one_window(&g_wins[i], i == g_nwin - 1);
    draw_dock();
    draw_cursor();
    syscall0(SYS_FB_FLIP);
    g_redraw = 0;
}

int main(void)
{
    printf("[UDESK] start: 64-bit user desktop\n");
    printf("[DESK-SHELL] K2.0 multi-window userspace desktop pid=%d\n", getpid());

    if ((int)syscall0(SYS_IPC_QUEUE_CREATE) < 0) {
        printf("[DESK-SHELL] FAIL ipc queue create\n");
        return 1;
    }
    publish_pid();

    /* 关键顺序：先 fork 启动器，再 FB_ACQUIRE，应用不继承 LFB 映射 */
    spawn_launcher();

    hepu_fb_desc_t desc;
    if ((int64_t)syscall1(SYS_FB_DESC, (uint64_t)(uintptr_t)&desc) < 0) {
        printf("[UDESK] FAIL fb_desc\n");
        return 1;
    }
    int acquire_32 = (desc.flags & HEPU_FB_FLAG_DOUBLE_BUFFERED) &&
                     (desc.flags & HEPU_FB_FLAG_ACQUIRE_32BPP);
    if (!desc.phys || !desc.width || !desc.height ||
        !(acquire_32 || (desc.bpp == 32 && desc.pitch >= desc.width * 4))) {
        printf("[UDESK] FAIL fb_desc contract\n");
        return 1;
    }
    g_fw = desc.width;
    g_fh = desc.height;
    g_fstride = acquire_32 ? desc.width : desc.pitch / 4;
    printf("[UDESK] fb_desc ok\n");

    uint64_t fbv = syscall1(SYS_FB_ACQUIRE, 0);
    if (!fbv || fbv == (uint64_t)-16) {
        printf("[UDESK] %s\n", fbv == (uint64_t)-16 ?
               "FAIL fb_acquire EBUSY" : "FAIL fb_acquire");
        return 1;
    }
    g_fb = (volatile uint32_t *)(uintptr_t)fbv;
    g_surf.px = (uint32_t *)(uintptr_t)fbv;
    g_surf.w = (int)g_fw;
    g_surf.h = (int)g_fh;
    g_surf.stride = (int)g_fstride;
    g_cursor_x = (int)g_fw / 2;
    g_cursor_y = (int)g_fh / 2;
    printf("[UDESK] fb_acquire ok, owner=this pid\n");

    draw_frame();
    printf("[UDESK] scene submitted to LFB\n");

    int ticks = 0;
    while (!g_quit) {
        process_messages();
        handle_input();
        if (g_redraw) draw_frame();
        ticks++;
        if (ticks == 3)
            printf("[UDESK] main loop alive, input active\n");
        msleep(10);
    }

    /* 退出前通知所有窗口走正常关闭路径，并释放 FB 前台 */
    for (int i = g_nwin - 1; i >= 0; i--)
        send_event_to_win(&g_wins[i], HDESK_EV_KEY, 27, 0, 0, 0);
    if (g_nwin > 0) msleep(60);
    syscall0(SYS_FB_RELEASE);
    syscall1(SYS_UNLINK, (uint64_t)(uintptr_t)HDESK_PATH_PID);
    syscall1(SYS_UNLINK, (uint64_t)(uintptr_t)HDESK_PATH_PID_DATA);
    printf("[DESK-SHELL] exit ticks=%d windows=%d\n", ticks, g_nwin);
    return 0;
}

void _start(void)
{
    exit(main());
}