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
 * K2.1/K2.2：64 位最终默认桌面（/bin/udesk64.elf）。
 * 支持最小化/最大化/任务栏、多应用启动；后台服务由 sys_sleep 泵驱动，
 * 本进程每 6 秒拉起一次 logd worker。桌面启动失败或退出时内核落文本模式。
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
#define TASKBAR_H      28
#define LAUNCH_CMD_MAX 128
#define MAX_EXT_APPS   8
#define EXT_PANEL_W    188
#define EXT_BTN_H      36
#define EXT_GAP        6
#define EXT_ERR_PATH   "/tmp/hepu-runapp.err"

typedef struct {
    char app_id[65];
    char name[49];
    char runtime[20];
    char session[16];
    char requires[192];
} ext_app_t;

typedef struct {
    int used;
    int win_id;
    int app_pid;
    int w, h, x, y;
    int surf_w, surf_h;
    int minimized;
    int maximized;
    int restore_x, restore_y, restore_w, restore_h;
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
static int g_loop_ticks;
static int g_exit_armed_until;
static const char *const g_dock_labels[7] = {"TERM", "FILES", "TASKS", "SET", "NOTES", "CALC", "EXIT"};
static const char *const g_dock_paths[7] = {
    "/bin/terminal_gui.elf", "/bin/files_gui.elf", "/bin/tasks_gui.elf",
    "/bin/settings_gui.elf", "/bin/notes_gui.elf", "/bin/calculator_gui.elf", 0
};
static ext_app_t g_ext[MAX_EXT_APPS];
static int g_ext_count;
static char g_ext_err[128];
static char g_ext_err_seen[128];
static int g_ext_err_until;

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
        /* D2: payload may carry extra argv separated by '\n'
         * (e.g. "/bin/hepu-runapp.elf\n<app_id>"); argv[0] is the target. */
        char *argv[5];
        int argc = 0;
        char *sp = path;
        while (argc < 4) {
            argv[argc++] = sp;
            char *nl = strchr(sp, '\n');
            if (!nl) break;
            *nl = 0;
            sp = nl + 1;
        }
        argv[argc] = 0;
        int pid = fork();
        if (pid < 0) {
            printf("[DESK-SHELL] FAIL launcher fork target=%s\n", path);
            continue;
        }
        if (pid == 0) {
            char *envp[1];
            envp[0] = 0;
            execve(argv[0], argv, envp);
            printf("[DESK-SHELL] FAIL execve %s\n", argv[0]);
            exit(127);
        }
        printf("[DESK-SHELL] launch pid=%d target=%s%s%s\n", pid, argv[0],
               argc > 1 ? " arg=" : "", argc > 1 ? argv[1] : "");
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

static void launch_cmd(const char *path, const char *arg)
{
    if (g_fd_launch < 0 || !path || !path[0]) return;
    int plen = (int)strlen(path);
    int alen = arg ? (int)strlen(arg) : 0;
    int len = plen + (arg ? 1 + alen : 0);
    if (plen <= 0 || len < plen || len >= LAUNCH_CMD_MAX) return;
    char buf[LAUNCH_CMD_MAX];
    int pos = 0;
    for (int i = 0; i < plen; i++) buf[pos++] = path[i];
    if (arg) {
        buf[pos++] = '\n';
        for (int i = 0; i < alen; i++) buf[pos++] = arg[i];
    }
    unsigned char l = (unsigned char)len;
    write(g_fd_launch, &l, 1);
    write(g_fd_launch, buf, (size_t)len);
    printf("[DESK-SHELL] launch request %s%s%s\n", path, arg ? " " : "", arg ? arg : "");
}

static void launch_app(const char *path) { launch_cmd(path, 0); }

/* -------------------------------------------------------------------------
 * D2: /data/apps/registry.tsv external apps (9 columns; col 9 requires).
 * Reloaded periodically; any add/remove refreshes the right-side panel.
 * ----------------------------------------------------------------------- */
static int ext_list_equal(const ext_app_t *a, int an, const ext_app_t *b, int bn)
{
    if (an != bn) return 0;
    for (int i = 0; i < an; i++) {
        if (strcmp(a[i].app_id, b[i].app_id)) return 0;
        if (strcmp(a[i].name, b[i].name)) return 0;
        if (strcmp(a[i].runtime, b[i].runtime)) return 0;
        if (strcmp(a[i].session, b[i].session)) return 0;
        if (strcmp(a[i].requires, b[i].requires)) return 0;
    }
    return 1;
}

static void ext_copy_field(char *dst, size_t cap, const char *src, size_t n)
{
    size_t o = 0;
    while (n && (*src == ' ' || *src == '\t')) { src++; n--; }
    while (n && (src[n - 1] == ' ' || src[n - 1] == '\t')) n--;
    while (o + 1 < cap && o < n) {
        unsigned char c = (unsigned char)src[o];
        dst[o] = (c >= 32 && c < 127) ? (char)c : '?';
        o++;
    }
    dst[o] = 0;
}

static void reload_ext_apps(void)
{
    static char buf[16384];
    static ext_app_t next[MAX_EXT_APPS];
    int next_n = 0;
    int fd = open("/data/apps/registry.tsv", 0);
    if (fd >= 0) {
        int total = 0;
        for (;;) {
            int n = read(fd, buf + total, (size_t)((int)sizeof(buf) - 1 - total));
            if (n <= 0) break;
            total += n;
            if (total >= (int)sizeof(buf) - 1) break;
        }
        close(fd);
        buf[total] = 0;
        char *p = buf;
        while (*p && next_n < MAX_EXT_APPS) {
            char *nl = strchr(p, '\n');
            if (nl) *nl = 0;
            if (p[0] && p[0] != '#') {
                char *cols[9];
                int nc = 0;
                char *q = p;
                while (nc < 9) {
                    cols[nc++] = q;
                    char *tab = strchr(q, '\t');
                    if (!tab) break;
                    *tab = 0;
                    q = tab + 1;
                }
                if (nc >= 7 && cols[0][0] && cols[5][0] == '/') {
                    ext_app_t *e = &next[next_n];
                    memset(e, 0, sizeof(*e));
                    ext_copy_field(e->app_id, sizeof(e->app_id), cols[0], strlen(cols[0]));
                    ext_copy_field(e->name, sizeof(e->name), cols[1], strlen(cols[1]));
                    if (!e->name[0]) {
                        for (int k = 0; e->app_id[k] && k < (int)sizeof(e->name) - 1; k++)
                            e->name[k] = e->app_id[k];
                        e->name[sizeof(e->name) - 1] = 0;
                    }
                    ext_copy_field(e->runtime, sizeof(e->runtime), cols[3], strlen(cols[3]));
                    ext_copy_field(e->session, sizeof(e->session), cols[4], strlen(cols[4]));
                    if (nc >= 9) ext_copy_field(e->requires, sizeof(e->requires), cols[8], strlen(cols[8]));
                    if (e->app_id[0]) next_n++;
                }
            }
            if (!nl) break;
            p = nl + 1;
        }
    }
    if (!ext_list_equal(g_ext, g_ext_count, next, next_n)) {
        memcpy(g_ext, next, (size_t)next_n * sizeof(ext_app_t));
        g_ext_count = next_n;
        g_redraw = 1;
        printf("[DESK-SHELL] registry apps=%d\n", g_ext_count);
        for (int i = 0; i < g_ext_count; i++)
            printf("[DESK-SHELL] ext[%d] id=%s name=%s %s/%s\n",
                   i, g_ext[i].app_id, g_ext[i].name, g_ext[i].runtime, g_ext[i].session);
    }
}

static void ext_metrics(int *px, int *py, int *pw, int *ph)
{
    if (px) *px = (int)g_fw - EXT_PANEL_W - 16;
    if (py) *py = TOPBAR_H + 14;
    if (pw) *pw = EXT_PANEL_W;
    if (ph) *ph = (g_ext_count > 0) ? (24 + g_ext_count * (EXT_BTN_H + EXT_GAP)) : 0;
}

static int hit_ext_app(int x, int y)
{
    if (g_ext_count <= 0) return -1;
    int py = TOPBAR_H + 14 + 24;
    if (x < (int)g_fw - EXT_PANEL_W - 16 || x >= (int)g_fw - 16) return -1;
    for (int i = 0; i < g_ext_count; i++) {
        int by = py + i * (EXT_BTN_H + EXT_GAP);
        if (y >= by && y < by + EXT_BTN_H) return i;
    }
    return -1;
}

static void launch_ext_app(int idx)
{
    if (idx < 0 || idx >= g_ext_count) return;
    printf("[DESK-SHELL] external app clicked id=%s\n", g_ext[idx].app_id);
    launch_cmd("/bin/hepu-runapp.elf", g_ext[idx].app_id);
}

static void poll_runapp_error(void)
{
    int fd = open(EXT_ERR_PATH, 0);
    if (fd < 0) return;
    char buf[128];
    int n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    syscall1(SYS_UNLINK, (uint64_t)(uintptr_t)EXT_ERR_PATH);
    if (n <= 0) return;
    while (n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == '\r')) n--;
    if (n <= 0) return;
    buf[n] = 0;
    if (!strcmp(buf, g_ext_err_seen)) return;
    int o = 0;
    while (buf[o] && o < (int)sizeof(g_ext_err_seen) - 1) {
        unsigned char c = (unsigned char)buf[o];
        g_ext_err[o] = (c >= 32 && c < 127) ? (char)c : '?';
        g_ext_err_seen[o] = g_ext_err[o];
        o++;
    }
    g_ext_err[o] = 0;
    g_ext_err_seen[o] = 0;
    g_ext_err_until = g_loop_ticks + 450;
    printf("[DESK-SHELL] runapp error: %s\n", g_ext_err);
    g_redraw = 1;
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

static int top_visible_win(void)
{
    for (int i = g_nwin - 1; i >= 0; i--)
        if (!g_wins[i].minimized) return i;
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
    return w && w->used && !w->minimized && x >= w->x && y >= w->y &&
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
    int max_y = (int)g_fh - DOCK_H - TASKBAR_H - (w->h + HDESK_TITLE_H) - 8;
    if (max_x < 8) max_x = 8;
    if (max_y < TOPBAR_H + 4) max_y = TOPBAR_H + 4;
    if (w->x < 8) w->x = 8;
    if (w->x > max_x) w->x = max_x;
    if (w->y < TOPBAR_H + 4) w->y = TOPBAR_H + 4;
    if (w->y > max_y) w->y = max_y;
}

/* Dock 七个按钮：TERM FILES TASKS SET NOTES CALC EXIT */
static void dock_metrics(int *sx, int *sy, int *sw, int *sh)
{
    int tw = 112, gap = 6;
    int avail = (int)g_fw - 24;
    tw = (avail - gap * 6) / 7;
    if (tw > 112) tw = 112;
    if (tw < 48) tw = 48;
    int total = 7 * tw + 6 * gap;
    int bx = ((int)g_fw - total) / 2;
    int by = (int)g_fh - 46;
    if (sx) *sx = bx;
    if (sy) *sy = by;
    if (sw) *sw = tw;
    if (sh) *sh = 32;
}

static int hit_dock(int x, int y)
{
    int sx, sy, tw, th;
    dock_metrics(&sx, &sy, &tw, &th);
    for (int i = 0; i < 7; i++) {
        int bx = sx + i * (tw + 6);
        if (x >= bx && x < bx + tw && y >= sy && y < sy + th) return i;
    }
    return -1;
}

/* 任务栏：Dock 上方一条窗口条，最小化窗口也留在这里可恢复。 */
static void taskbar_metrics(int *sx, int *sy, int *sw, int *sh, int *chipw)
{
    int y = (int)g_fh - DOCK_H - TASKBAR_H;
    if (sy) *sy = y;
    if (sx) *sx = 8;
    if (sw) *sw = (int)g_fw - 16;
    if (sh) *sh = TASKBAR_H - 4;
    int cw = 150, gap = 4;
    if (g_nwin > 0) {
        cw = ((int)g_fw - 16 - (g_nwin - 1) * gap - 4) / g_nwin;
        if (cw > 150) cw = 150;
        if (cw < 60) cw = 60;
    }
    if (chipw) *chipw = cw;
}

static int hit_taskbar(int x, int y)
{
    int sx, sy, sw, sh, cw;
    taskbar_metrics(&sx, &sy, &sw, &sh, &cw);
    if (y < sy || y >= sy + sh) return -1;
    for (int i = 0; i < g_nwin; i++) {
        int bx = sx + 2 + i * (cw + 4);
        if (x >= bx && x < bx + cw) return i;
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
    win->surf_w = w;
    win->surf_h = h;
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
static void toggle_maximize(shell_win_t *w)
{
    if (!w) return;
    if (!w->maximized) {
        w->restore_x = w->x; w->restore_y = w->y;
        w->restore_w = w->w; w->restore_h = w->h;
        w->maximized = 1;
        w->x = 8;
        w->y = TOPBAR_H + 4;
        w->w = (int)g_fw - 16;
        w->h = (int)g_fh - TOPBAR_H - DOCK_H - TASKBAR_H - 16;
        if (w->w < 120) w->w = 120;
        if (w->h < 80) w->h = 80;
    } else {
        w->maximized = 0;
        w->x = w->restore_x; w->y = w->restore_y;
        w->w = w->restore_w; w->h = w->restore_h;
        clamp_win(w);
    }
    printf("[DESK-SHELL] maximize win=%d on=%d x=%d y=%d w=%d h=%d\n",
           w->win_id, w->maximized, w->x, w->y, w->w, w->h);
    g_redraw = 1;
}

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
            int ti = top_visible_win();
            if (ti >= 0) {
                send_event_to_win(&g_wins[ti], HDESK_EV_KEY,
                                  (int)ev.code, 0, 0, (int)ev.buttons);
                g_redraw = 1;
            }
            /* 空桌面 ESC 不再退出桌面（最终桌面不允许误触退出）。 */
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
            if (up) {
                if (g_drag_id > 0) {
                    int di = find_win_by_id(g_drag_id);
                    if (di >= 0)
                        printf("[DESK-SHELL] drag end win=%d x=%d y=%d\n",
                               g_wins[di].win_id, g_wins[di].x, g_wins[di].y);
                }
                g_drag_id = 0;
            }

            if (down) {
                /* 任务栏优先：点最小化窗口的 chip 恢复并抬升 */
                int tb = hit_taskbar(ev.x, ev.y);
                if (tb >= 0) {
                    g_wins[tb].minimized = 0;
                    printf("[DESK-SHELL] taskbar restore win=%d\n", g_wins[tb].win_id);
                    raise_win(tb);
                    g_drag_id = 0;
                    g_redraw = 1;
                    continue;
                }
                int tile = hit_dock(ev.x, ev.y);
                if (tile >= 0) {
                    if (tile == 6) {
                        if (g_exit_armed_until > g_loop_ticks) {
                            printf("[DESK-SHELL] dock EXIT confirmed\n");
                            g_quit = 1;
                        } else {
                            g_exit_armed_until = g_loop_ticks + 300;
                            printf("[DESK-SHELL] dock EXIT armed (click again within 3s)\n");
                        }
                    } else if (tile >= 0 && g_dock_paths[tile]) {
                        launch_app(g_dock_paths[tile]);
                    }
                    g_redraw = 1;
                    continue;
                }
                if (hit_window(ev.x, ev.y) < 0) {
                    int exi = hit_ext_app(ev.x, ev.y);
                    if (exi >= 0) {
                        launch_ext_app(exi);
                        g_redraw = 1;
                        continue;
                    }
                }
                int idx = hit_window(ev.x, ev.y);
                if (idx >= 0) {
                    raise_win(idx);
                    idx = top_visible_win();
                    shell_win_t *w = &g_wins[idx];
                    int rgt = w->x + w->w;
                    /* 标题栏按钮：X 关闭 / 方框最大化 / 横线最小化 */
                    if (ev.y >= w->y + 4 && ev.y < w->y + 24) {
                        if (ev.x >= rgt - 26 && ev.x < rgt - 6) {
                            printf("[DESK-SHELL] title close clicked win=%d\n", w->win_id);
                            send_event_to_win(w, HDESK_EV_KEY, 27, 0, 0, 0);
                            g_redraw = 1;
                            continue;
                        }
                        if (ev.x >= rgt - 50 && ev.x < rgt - 30) {
                            toggle_maximize(w);
                            continue;
                        }
                        if (ev.x >= rgt - 74 && ev.x < rgt - 54) {
                            w->minimized = 1;
                            g_drag_id = 0;
                            g_redraw = 1;
                            printf("[DESK-SHELL] minimized win=%d\n", w->win_id);
                            continue;
                        }
                    }
                    if (ev.y < w->y + HDESK_TITLE_H) {
                        g_drag_id = w->win_id;
                        g_drag_dx = ev.x - w->x;
                        g_drag_dy = ev.y - w->y;
                        printf("[DESK-SHELL] drag start win=%d\n", w->win_id);
                        g_redraw = 1;
                        continue;
                    }
                }
            }

            int ti = top_visible_win();
            if (ti >= 0) {
                /* 只把内容区点击/移动/释放交给最上层可见窗口；坐标转为窗口局部坐标，
                 * 最大化缩放时映射回应用表面坐标。 */
                shell_win_t *w = &g_wins[ti];
                int lx = ev.x - w->x;
                int ly = ev.y - (w->y + HDESK_TITLE_H);
                if (w->w != w->surf_w && w->w > 0)
                    lx = lx * w->surf_w / w->w;
                if (w->h != w->surf_h && w->h > 0)
                    ly = ly * w->surf_h / w->h;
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
    int gap = 6;
    int bar_x = sx - 10, bar_y = sy - 9;
    int bar_w = 7 * tw + 6 * gap + 20, bar_h = 48;
    hui_fill_rect(&g_surf, bar_x + 4, bar_y + 5, bar_w, bar_h, 0x00080C14u);
    hui_fill_rect(&g_surf, bar_x, bar_y, bar_w, bar_h, 0x00202834u);
    hui_draw_frame(&g_surf, bar_x, bar_y, bar_w, bar_h, 2, HUI_COLOR_BORDER);

    int text_scale = (tw >= 88) ? 2 : 1;
    int armed = g_exit_armed_until > g_loop_ticks;
    for (int i = 0; i < 7; i++) {
        int bx = sx + i * (tw + gap), by = sy;
        int hot = g_cursor_x >= bx && g_cursor_x < bx + tw &&
                  g_cursor_y >= by && g_cursor_y < by + th;
        uint32_t fill = (i == 6) ? (hot ? 0x00804040u : 0x00503030u)
                                 : (hot ? HUI_COLOR_BTN_HOT : HUI_COLOR_BTN);
        hui_fill_rect(&g_surf, bx, by, tw, th, fill);
        hui_draw_frame(&g_surf, bx, by, tw, th, 2, HUI_COLOR_BORDER);
        const char *label = (i == 6 && armed) ? "SURE" : g_dock_labels[i];
        int ty = by + (th - 16 * text_scale) / 2;
        hui_draw_text_center(&g_surf, bx, ty, tw, label, text_scale, HUI_COLOR_TEXT);
    }
}

static void draw_taskbar(void)
{
    int sx, sy, sw, sh, cw;
    taskbar_metrics(&sx, &sy, &sw, &sh, &cw);
    hui_fill_rect(&g_surf, 0, sy, (int)g_fw, TASKBAR_H, 0x00141C26u);
    hui_fill_rect(&g_surf, 0, sy, (int)g_fw, 1, HUI_COLOR_BORDER);
    for (int i = 0; i < g_nwin; i++) {
        int bx = sx + 2 + i * (cw + 4);
        int focused = (i == top_visible_win());
        uint32_t fill = g_wins[i].minimized ? 0x00202834u :
                        (focused ? 0x00304858u : 0x0028303Cu);
        if (g_cursor_x >= bx && g_cursor_x < bx + cw &&
            g_cursor_y >= sy + 2 && g_cursor_y < sy + sh)
            fill = HUI_COLOR_BTN_HOT;
        hui_fill_rect(&g_surf, bx, sy + 2, cw, sh - 2, fill);
        hui_draw_frame(&g_surf, bx, sy + 2, cw, sh - 2, 1, HUI_COLOR_BORDER);
        char t[20];
        int k = 0;
        const char *src = g_wins[i].title[0] ? g_wins[i].title : "APP";
        for (; src[k] && k < 15; k++) t[k] = src[k];
        t[k] = 0;
        hui_draw_text(&g_surf, bx + 6, sy + 7, t, 1,
                      g_wins[i].minimized ? HUI_COLOR_MUTED : HUI_COLOR_TEXT);
    }
}

static int read_theme(void)
{
    int fd = open("/data/k2_theme", 0);
    if (fd < 0) return 1;
    char c = 0;
    int n = read(fd, &c, 1);
    close(fd);
    if (n == 1 && c >= '1' && c <= '3') return c - '0';
    return 1;
}

static void draw_background(void)
{
    int theme = read_theme();
    uint32_t bg = 0x00101828u, top = HUI_COLOR_TOPBAR, accent = HUI_COLOR_ACCENT;
    uint32_t band0 = 0x00142030u;
    if (theme == 2) { bg = 0x00101C16u; band0 = 0x0016241Cu; top = 0x00203C2Cu; accent = 0x0040A070u; }
    else if (theme == 3) { bg = 0x00201A14u; band0 = 0x002C2218u; top = 0x00403020u; accent = 0x00C09050u; }
    hui_fill_rect(&g_surf, 0, 0, (int)g_fw, (int)g_fh, bg);
    for (int i = 0; i < 6; i++) {
        uint32_t c = band0 + (uint32_t)(i * 0x00010202u);
        hui_fill_rect(&g_surf, 0, 120 + i * 88, (int)g_fw, 88, c);
    }
    hui_fill_rect(&g_surf, 0, 0, (int)g_fw, TOPBAR_H, top);
    hui_fill_rect(&g_surf, 0, TOPBAR_H, (int)g_fw, 2, accent);
    hui_draw_text(&g_surf, 18, 10, "HEPU DESKTOP", 2, HUI_COLOR_TEXT);
    hui_draw_text(&g_surf, 218, 12, "64-BIT RING3 SHELL", 2, HUI_COLOR_MUTED);
    hui_draw_text(&g_surf, 524, 12, "K2 FINAL DEFAULT", 2, accent);

    char right[96];
    int pos = 0;
    append_str(right, &pos, sizeof(right), "WINDOWS ");
    append_int(right, &pos, sizeof(right), g_nwin);
    append_str(right, &pos, sizeof(right), " / MAX ");
    append_int(right, &pos, sizeof(right), MAX_WINS);
    hui_draw_text(&g_surf, (int)g_fw - 232, 12, right, 2, accent);

    if (g_nwin == 0) {
        hui_draw_text(&g_surf, 80, 170, "USERSPACE DESKTOP", 3, HUI_COLOR_TEXT);
        hui_draw_text(&g_surf, 80, 224, "TERM / FILES / TASKS / SET / NOTES / CALC", 2, HUI_COLOR_MUTED);
        hui_draw_text(&g_surf, 80, 260, "WINDOWS USE IPC + SHARED SURFACES", 2, HUI_COLOR_MUTED);
        hui_draw_text(&g_surf, 80, 296, "DOCK EXIT REQUIRES A SECOND CONFIRM CLICK", 2, HUI_COLOR_MUTED);
        hui_draw_text(&g_surf, 80, 344, "DESKTOP FAILURE FALLS BACK TO TEXT MODE", 2, accent);
    }
}

static void blit_window(shell_win_t *w)
{
    if (!w->px || w->minimized) return;
    uint32_t *dst = g_surf.px;
    const uint32_t *src = w->px;
    int sx = w->x, sy = w->y + HDESK_TITLE_H;
    int fast = (w->w == w->surf_w && w->h == w->surf_h);
    for (int yy = 0; yy < w->h; yy++) {
        int dy = sy + yy;
        if (dy < TOPBAR_H || dy >= (int)g_fh - DOCK_H - TASKBAR_H) continue;
        uint32_t *drow = dst + (uint32_t)dy * (uint32_t)g_surf.stride;
        int syy = fast ? yy : (yy * w->surf_h / w->h);
        if (syy < 0) syy = 0;
        if (syy >= w->surf_h) syy = w->surf_h - 1;
        const uint32_t *srow = src + (uint32_t)syy * (uint32_t)w->surf_w;
        for (int xx = 0; xx < w->w; xx++) {
            int dx = sx + xx;
            if (dx < 0 || dx >= (int)g_fw) continue;
            int sxx = fast ? xx : (xx * w->surf_w / w->w);
            if (sxx < 0) sxx = 0;
            if (sxx >= w->surf_w) sxx = w->surf_w - 1;
            drow[dx] = srow[sxx];
        }
    }
}

static void draw_title_button(int x, int y, int hot, uint32_t base, const char *glyph)
{
    hui_fill_rect(&g_surf, x, y, 20, 20, hot ? 0x00E06060u : base);
    hui_draw_text(&g_surf, x + 4, y + 3, glyph, 2, HUI_COLOR_TEXT);
}

static void draw_one_window(shell_win_t *w, int focused)
{
    if (w->minimized) return;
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
    hui_draw_text(&g_surf, ox + 10, oy + 7,
                  w->title[0] ? w->title : "APP", 2,
                  focused ? HUI_COLOR_TEXT : HUI_COLOR_MUTED);

    int rgt = ox + ow;
    int by = oy + 4;
    draw_title_button(rgt - 26, by,
        g_cursor_x >= rgt - 26 && g_cursor_x < rgt - 6 && g_cursor_y >= by && g_cursor_y < by + 20,
        HUI_COLOR_ERR, "X");
    draw_title_button(rgt - 50, by,
        g_cursor_x >= rgt - 50 && g_cursor_x < rgt - 30 && g_cursor_y >= by && g_cursor_y < by + 20,
        0x002F4858u, w->maximized ? "<>" : "[]");
    draw_title_button(rgt - 74, by,
        g_cursor_x >= rgt - 74 && g_cursor_x < rgt - 54 && g_cursor_y >= by && g_cursor_y < by + 20,
        0x00304048u, "-");

    blit_window(w);
}

static void draw_ext_panel(void)
{
    if (g_ext_count <= 0) return;
    int x, y, w, h;
    ext_metrics(&x, &y, &w, &h);
    hui_fill_rect(&g_surf, x + 3, y + 4, w, h, 0x00080C14u);
    hui_fill_rect(&g_surf, x, y, w, h, 0x00141C26u);
    hui_draw_frame(&g_surf, x, y, w, h, 2, HUI_COLOR_BORDER);
    hui_draw_text(&g_surf, x + 10, y + 7, "INSTALLED APPS", 1, HUI_COLOR_ACCENT);
    for (int i = 0; i < g_ext_count; i++) {
        int by = y + 24 + i * (EXT_BTN_H + EXT_GAP);
        int hot = g_cursor_x >= x && g_cursor_x < x + w &&
                  g_cursor_y >= by && g_cursor_y < by + EXT_BTN_H;
        hui_fill_rect(&g_surf, x + 6, by, w - 12, EXT_BTN_H,
                      hot ? HUI_COLOR_BTN_HOT : HUI_COLOR_BTN);
        hui_draw_frame(&g_surf, x + 6, by, w - 12, EXT_BTN_H, 2, HUI_COLOR_BORDER);
        char label[22];
        int k = 0;
        for (; g_ext[i].name[k] && k < 18; k++) label[k] = g_ext[i].name[k];
        label[k] = 0;
        hui_draw_text(&g_surf, x + 16, by + 10, label, 1, HUI_COLOR_TEXT);
        const char *tag = g_ext[i].session[0] ? g_ext[i].session : g_ext[i].runtime;
        hui_draw_text(&g_surf, x + w - 60, by + 10, tag, 1, HUI_COLOR_MUTED);
    }
}

static void draw_runapp_banner(void)
{
    if (!g_ext_err[0] || g_loop_ticks > g_ext_err_until) return;
    int len = (int)strlen(g_ext_err);
    int w = len * 8 + 120;
    if (w > (int)g_fw - 40) w = (int)g_fw - 40;
    if (w < 260) w = 260;
    int x = ((int)g_fw - w) / 2;
    int y = (int)g_fh - DOCK_H - TASKBAR_H - 36;
    hui_fill_rect(&g_surf, x + 3, y + 4, w, 28, 0x00080C14u);
    hui_fill_rect(&g_surf, x, y, w, 28, 0x00702020u);
    hui_draw_frame(&g_surf, x, y, w, 28, 2, 0x00E08080u);
    char msg[96];
    int o = 0;
    append_str(msg, &o, sizeof(msg), "ERROR: ");
    int limit = w / 8 - 10;
    for (int i = 0; o < limit && o < (int)sizeof(msg) - 1 && g_ext_err[i]; i++)
        msg[o++] = g_ext_err[i];
    msg[o] = 0;
    hui_draw_text(&g_surf, x + 10, y + 7, msg, 1, HUI_COLOR_TEXT);
}

static void draw_frame(void)
{
    draw_background();
    draw_ext_panel();
    draw_taskbar();
    int top = top_visible_win();
    for (int i = 0; i < g_nwin; i++)
        draw_one_window(&g_wins[i], i == top);
    draw_dock();
    draw_runapp_banner();
    draw_cursor();
    syscall0(SYS_FB_FLIP);
    g_redraw = 0;
}

int main(void)
{
    printf("[UDESK] start: 64-bit user desktop\n");
    printf("[DESK-SHELL] K2.1 multi-window userspace desktop pid=%d\n", getpid());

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

    reload_ext_apps();
    int ticks = 0;
    /* Keep g_loop_ticks valid during the first frame (banner/armed state). */
    g_loop_ticks = 0;
    draw_frame();
    printf("[UDESK] scene submitted to LFB\n");

    while (!g_quit) {
        g_loop_ticks = ticks;
        process_messages();
        handle_input();
        if (ticks > 0 && (ticks % 100) == 0) reload_ext_apps();
        if (ticks > 0 && (ticks % 20) == 0) poll_runapp_error();
        if (g_redraw) draw_frame();
        ticks++;
        if (ticks == 3)
            printf("[UDESK] main loop alive, input active\n");
        /* OPEN-05/K2.1: 非驻留 logd worker 每 6 秒一次；由启动器 fork+exec 并收尸，
         * 不阻塞合成器，也不依赖内核 hpdesk 主循环。 */
        if (ticks > 0 && (ticks % 600) == 0) {
            launch_app("/bin/logd.elf");
            printf("[DESK-SHELL] logd worker requested tick=%d\n", ticks);
        }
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