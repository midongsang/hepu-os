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
#include "hepu/hpdesk_icons_data.h"
#include "input_uapi.h"
#include "wp_png.h"

typedef struct {
    uint64_t phys;
    uint32_t width, height, pitch, bpp, format, flags;
} hepu_fb_desc_t;

#define HEPU_FB_FLAG_DOUBLE_BUFFERED 0x1u
#define HEPU_FB_FLAG_ACQUIRE_32BPP    0x2u
#define O_WRONLY 1
#define O_CREAT  0x40

#define MAX_WINS       6
#define TOPBAR_H       44
#define TASKBAR_H      34
#define LAUNCH_CMD_MAX 128
#define MAX_EXT_APPS   16
#define EXT_ERR_PATH   "/tmp/hepu-runapp.err"

/* hpdesk-style ring3 appearance */
#define SIDE_X         10
#define SIDE_Y         48
#define SIDE_W         280
#define SIDE_H         500
#define APP_CELL_W     80
#define APP_CELL_H     88
#define APP_COLS       3
#define APP_ROWS       4
#define APP_GRID_X     20
#define APP_GRID_Y     87
#define APP_ICON_SZ    48
#define N_BUILTIN_APPS 6
#define MAX_APPS_TOTAL (N_BUILTIN_APPS + MAX_EXT_APPS)
#define BG_CACHE_MAX_PIXELS (1024 * 768)
/* hpdesk hs_launcher_render 同源几何：500x350 卡片、6 列 x 3 可见行。 */
#define LAUNCH_W 500
#define LAUNCH_H 350
#define LAUNCH_COLS 6
#define LAUNCH_ROWS 3
#define LAUNCH_QUERY_MAX 64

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
static const char *const g_app_labels[N_BUILTIN_APPS] = {
    "Terminal", "Files", "Tasks", "Settings", "Notes", "Calculator"
};
/* hpdesk HEPU_APP_LIST 同源图标映射（顺序与本表一致）。 */
static const uint32_t *const g_app_icons[N_BUILTIN_APPS] = {
    hs_ico_menu_bar, hs_ico_home_v2, hs_ico_clock,
    hs_ico_settings, hs_ico_doc_list, hs_ico_add
};
static const char *const g_app_paths[N_BUILTIN_APPS] = {
    "/bin/terminal_gui.elf", "/bin/files_gui.elf", "/bin/tasks_gui.elf",
    "/bin/settings_gui.elf", "/bin/notes_gui.elf", "/bin/calculator_gui.elf"
};
static ext_app_t g_ext[MAX_EXT_APPS];
static int g_ext_count;
static char g_ext_err[128];
static char g_ext_err_seen[128];
static int g_sidebar_open;
static int g_side_tab; /* 0=apps, 1=weather */
static int g_side_scroll; /* Apps 网格可见行起点（0..rows-5） */
static int g_launcher_open;
static char g_launcher_query[LAUNCH_QUERY_MAX];
static int g_launcher_sel = -1;
static int g_launcher_scroll;
static void sidebar_set_open(int v);

typedef struct {
    uint32_t topbar, topfg, side, sidefg, sidemuted, sideborder;
    uint32_t accent, tile, tilehot, tileglyph;
    uint32_t window, title, titleunf, border, text, muted, btn, btnhot;
    uint32_t err, ok, shadow, bg;
} desk_pal_t;
static desk_pal_t g_pal;
static uint32_t g_bg_cache[BG_CACHE_MAX_PIXELS];
static int g_bg_cache_theme = -1;
static int g_bg_cache_wp = -1;
static int g_bg_cache_layout = -1;
static int g_bg_cache_w, g_bg_cache_h;
static const char *const g_wp_names[6] = {
    "DEFAULT", "WARM", "SANTORINI", "DUSK", "OCEAN", "SOLID"
};
static const char *const g_wp_png_paths[3] = {
    "/usr/share/wallpapers/wallpaper.png",
    "/usr/share/wallpapers/wallpaper-1.png",
    "/usr/share/wallpapers/wallpaper-2.png"
};
static const char *const g_wp_layout_names[5] = {
    "FILL", "FIT", "STRETCH", "TILE", "CENTER"
};
static const char *const g_topbar_names[3] = {"FULL", "COMPACT", "HIDDEN"};
static int read_topbar_mode(void);
static int topbar_inset(void);
static uint64_t g_now_sec;
static int g_clock_minute = -1;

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

static void write_digit_file(const char *path, int v)
{
    char b[2];
    b[0] = (char)('0' + v);
    b[1] = 0;
    int fd = open(path, O_WRONLY | O_CREAT);
    if (fd >= 0) {
        write(fd, b, 1);
        close(fd);
    }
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

static int tile_count(void)
{
    return N_BUILTIN_APPS + g_ext_count;
}

static int sidebar_rows(void)
{
    return (tile_count() + APP_COLS - 1) / APP_COLS;
}

static int sidebar_max_scroll(void)
{
    int m = sidebar_rows() - APP_ROWS;
    return m > 0 ? m : 0;
}

static void sidebar_clamp_scroll(void)
{
    int m = sidebar_max_scroll();
    if (g_side_scroll > m) g_side_scroll = m;
    if (g_side_scroll < 0) g_side_scroll = 0;
}

/* 可见槽位 0..11（APP_ROWS=4 行 x 3 列）；逻辑下标 = g_side_scroll*3 + slot。 */
static void sidebar_slot_rect(int slot, int *x, int *y, int *w, int *h)
{
    int col = slot % APP_COLS;
    int row = slot / APP_COLS;
    if (x) *x = SIDE_X + APP_GRID_X + col * APP_CELL_W;
    if (y) *y = SIDE_Y + APP_GRID_Y + row * APP_CELL_H;
    if (w) *w = APP_CELL_W;
    if (h) *h = APP_CELL_H;
}

static int sidebar_tile_at(int x, int y)
{
    if (!g_sidebar_open || g_side_tab != 0) return -1;
    int n = tile_count();
    int slots = APP_COLS * APP_ROWS;
    for (int slot = 0; slot < slots; slot++) {
        int idx = g_side_scroll * APP_COLS + slot;
        if (idx >= n) break;
        int cx, cy, cw, ch;
        sidebar_slot_rect(slot, &cx, &cy, &cw, &ch);
        if (x >= cx && x < cx + cw && y >= cy && y < cy + ch) return idx;
    }
    return -1;
}

/* 侧栏滚动条：总行数 > 5 时显示在右侧；点击轨道任意位置直接定位到对应行。 */
#define SIDE_SB_X (SIDE_X + SIDE_W - 10)
#define SIDE_SB_Y (SIDE_Y + 84)
#define SIDE_SB_W 6
#define SIDE_SB_H (SIDE_H - 102)

static int sidebar_scrollbar_hit(int x, int y)
{
    if (!g_sidebar_open || g_side_tab != 0) return 0;
    int maxs = sidebar_max_scroll();
    if (maxs <= 0) return 0;
    return x >= SIDE_SB_X - 8 && x < SIDE_SB_X + SIDE_SB_W + 4 &&
           y >= SIDE_SB_Y && y < SIDE_SB_Y + SIDE_SB_H;
}

static void sidebar_scroll_to_y(int y)
{
    int maxs = sidebar_max_scroll();
    if (maxs <= 0) { g_side_scroll = 0; return; }
    int rel = y - SIDE_SB_Y;
    if (rel < 0) rel = 0;
    if (rel > SIDE_SB_H) rel = SIDE_SB_H;
    int v = (rel * maxs + SIDE_SB_H / 2) / SIDE_SB_H;
    if (v < 0) v = 0;
    if (v > maxs) v = maxs;
    g_side_scroll = v;
}

static int sidebar_key_scroll(int key)
{
    if (!g_sidebar_open || g_side_tab != 0) return 0;
    int maxs = sidebar_max_scroll();
    if (maxs <= 0) return 0;
    int old = g_side_scroll;
    if (key == 0x90) g_side_scroll--;        /* UP */
    else if (key == 0x91) g_side_scroll++;   /* DOWN */
    else if (key == 0x94) g_side_scroll -= APP_ROWS; /* PGUP */
    else if (key == 0x95) g_side_scroll += APP_ROWS; /* PGDN */
    else return 0;
    sidebar_clamp_scroll();
    return g_side_scroll != old;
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
    int top = topbar_inset() + 4;
    int max_y = (int)g_fh - TASKBAR_H - 10 - (w->h + HDESK_TITLE_H);
    if (max_x < 8) max_x = 8;
    if (max_y < top) max_y = top;
    if (w->x < 8) w->x = 8;
    if (w->x > max_x) w->x = max_x;
    if (w->y < top) w->y = top;
    if (w->y > max_y) w->y = max_y;
}

static int in_rect(int px, int py, int x, int y, int w, int h)
{
    return px >= x && px < x + w && py >= y && py < y + h;
}

/* Taskbar appears only while windows exist (hpdesk style: clean desktop when
 * empty). It stays centered and narrow enough not to overlap the weather card. */
static void taskbar_metrics(int *sx, int *sy, int *sw, int *sh, int *chipw)
{
    int n = g_nwin;
    int pad = 8, gap = 4;
    int avail = (int)g_fw - 2 * 180;
    if (avail < 360) avail = (int)g_fw - 24;
    int cw = 140;
    if (n > 0) {
        cw = (avail - pad * 2 - (n - 1) * gap) / n;
        if (cw > 140) cw = 140;
        if (cw < 72) cw = 72;
    }
    int total = pad * 2 + (n > 0 ? n * cw + (n - 1) * gap : 0);
    if (sx) *sx = ((int)g_fw - total) / 2;
    if (sy) *sy = (int)g_fh - 40;
    if (sw) *sw = total;
    if (sh) *sh = 32;
    if (chipw) *chipw = cw;
}

static int hit_taskbar(int x, int y)
{
    if (g_nwin <= 0) return -1;
    int sx, sy, sw, sh, cw;
    taskbar_metrics(&sx, &sy, &sw, &sh, &cw);
    if (y < sy || y >= sy + sh) return -1;
    for (int i = 0; i < g_nwin; i++) {
        int bx = sx + 8 + i * (cw + 4);
        if (x >= bx && x < bx + cw) return i;
    }
    return -1;
}

static int hit_power_button(int x, int y)
{
    if (read_topbar_mode() == 2) return 0;
    return in_rect(x, y, (int)g_fw - 54, 8, 44, 32);
}

static int hit_weather_card(int x, int y)
{
    return in_rect(x, y, (int)g_fw - 166, (int)g_fh - 126, 152, 106);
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
    int max_h = (int)g_fh - topbar_inset() - TASKBAR_H - 48;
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
        int top = topbar_inset();
        w->x = 8;
        w->y = top + 4;
        w->w = (int)g_fw - 16;
        w->h = (int)g_fh - top - TASKBAR_H - 28;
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

static void launch_tile(int idx)
{
    if (idx < 0) return;
    if (idx < N_BUILTIN_APPS) {
        launch_app(g_app_paths[idx]);
        return;
    }
    int e = idx - N_BUILTIN_APPS;
    if (e >= 0 && e < g_ext_count) launch_ext_app(e);
}

/* -------------------------------------------------------------------------
 * S2c：hpdesk 独立程序启动器（500x350 卡片、搜索前缀过滤、6 列 x 3 行网格）
 * 入口：顶栏左区（FULL 的 HEPU/工作区、COMPACT 的 HEPU 胶囊）点击；空桌面
 * 按空格。打开期间独占键盘，输入/退格/方向键/回车/Esc 与鼠标点击单元格。
 * ----------------------------------------------------------------------- */
static const char *app_name_at(int gi)
{
    if (gi >= 0 && gi < N_BUILTIN_APPS) return g_app_labels[gi];
    int e = gi - N_BUILTIN_APPS;
    if (e >= 0 && e < g_ext_count) return g_ext[e].name;
    return "";
}

static int app_query_match(const char *name, const char *q)
{
    if (!q || !q[0]) return 1;
    for (int i = 0; q[i]; i++) {
        int a = (unsigned char)name[i];
        int b = (unsigned char)q[i];
        if (!a) return 0;
        if (a >= 'A' && a <= 'Z') a += 32;
        if (b >= 'A' && b <= 'Z') b += 32;
        if (a != b) return 0;
    }
    return 1;
}

static int launcher_filter(int *out)
{
    int nm = 0;
    int total = N_BUILTIN_APPS + g_ext_count;
    for (int i = 0; i < total && nm < MAX_APPS_TOTAL; i++) {
        if (app_query_match(app_name_at(i), g_launcher_query))
            out[nm++] = i;
    }
    return nm;
}

static void launcher_geom(int *x, int *y, int *list_y, int *pad,
                          int *cell_w, int *cell_h)
{
    int cx = ((int)g_fw - LAUNCH_W) / 2;
    int cy = ((int)g_fh - LAUNCH_H) / 2 - 50;
    if (cx < 0) cx = 0;
    if (cy < 0) cy = 0;
    *x = cx; *y = cy;
    *list_y = cy + 68;
    *pad = 18;
    *cell_w = (LAUNCH_W - 36) / LAUNCH_COLS;
    *cell_h = 92;
}

static int launcher_mouse_down(int x, int y)
{
    if (!g_launcher_open) return 0;
    int cx, cy, list_y, pad, cw, ch;
    launcher_geom(&cx, &cy, &list_y, &pad, &cw, &ch);
    if (x < cx || x >= cx + LAUNCH_W || y < cy || y >= cy + LAUNCH_H) {
        g_launcher_open = 0;
        printf("[DESK-SHELL] launcher close (outside click)\n");
        return 0;
    }
    int match[MAX_APPS_TOTAL];
    int nm = launcher_filter(match);
    int rows = (nm + LAUNCH_COLS - 1) / LAUNCH_COLS;
    int maxs = rows - LAUNCH_ROWS;
    if (maxs < 0) maxs = 0;
    /* 右侧滚动条轨道点击：按比例定位可见行起点。 */
    int sb_x = cx + LAUNCH_W - 16;
    int sb_y = list_y + 6;
    int sb_h = LAUNCH_ROWS * ch - 12;
    if (rows > LAUNCH_ROWS && x >= sb_x && x < cx + LAUNCH_W - 2 &&
        y >= sb_y && y < sb_y + sb_h) {
        int rel = y - sb_y;
        if (rel < 0) rel = 0;
        if (rel > sb_h) rel = sb_h;
        int s = (rel * maxs + sb_h / 2) / sb_h;
        if (s < 0) s = 0;
        if (s > maxs) s = maxs;
        g_launcher_scroll = s;
        printf("[DESK-SHELL] launcher scroll=%d\n", g_launcher_scroll);
        return 1;
    }
    int gx = x - (cx + pad);
    int gy = y - list_y;
    if (gx >= 0 && gx < LAUNCH_COLS * cw && gy >= 0 && gy < LAUNCH_ROWS * ch) {
        int r = gy / ch;
        int c = gx / cw;
        int pos = (g_launcher_scroll + r) * LAUNCH_COLS + c;
        if (pos >= 0 && pos < nm) {
            int gi = match[pos];
            g_launcher_sel = pos;
            g_launcher_open = 0;
            printf("[DESK-SHELL] launcher click launch idx=%d name=%s\n",
                   gi, app_name_at(gi));
            launch_tile(gi);
            return 1;
        }
    }
    return 0;
}

static void launcher_handle_key(int key)
{
    int match[MAX_APPS_TOTAL];
    int nm = launcher_filter(match);
    if (key == 27) { /* ESC */
        g_launcher_open = 0;
        printf("[DESK-SHELL] launcher close (esc)\n");
        return;
    }
    int dir = 0;
    if (key == 0x90) dir = -LAUNCH_COLS;      /* UP (keyboard64/USB 0x90..0x93) */
    else if (key == 0x91) dir = LAUNCH_COLS;  /* DOWN */
    else if (key == 0x92) dir = -1;           /* LEFT */
    else if (key == 0x93) dir = 1;            /* RIGHT */
    if (dir != 0) {
        if (nm > 0) {
            int cur = (g_launcher_sel >= 0 && g_launcher_sel < nm) ? g_launcher_sel : 0;
            int t = cur + dir;
            if (t >= 0 && t < nm) g_launcher_sel = t;
        }
        return;
    }
    if (key == '\n' || key == '\r') {
        if (g_launcher_sel >= 0 && g_launcher_sel < nm) {
            int gi = match[g_launcher_sel];
            printf("[DESK-SHELL] launcher enter launch idx=%d name=%s\n",
                   gi, app_name_at(gi));
            g_launcher_open = 0;
            launch_tile(gi);
        }
        return;
    }
    if (key == '\b' || key == 127) {
        int len = (int)strlen(g_launcher_query);
        if (len > 0) {
            g_launcher_query[len - 1] = 0;
            g_launcher_scroll = 0;
            int nm2 = launcher_filter(match);
            g_launcher_sel = nm2 > 0 ? 0 : -1;
        }
        return;
    }
    if (key >= 0x20 && key < 0x7F) {
        int len = (int)strlen(g_launcher_query);
        if (len < LAUNCH_QUERY_MAX - 1) {
            g_launcher_query[len] = (char)key;
            g_launcher_query[len + 1] = 0;
            g_launcher_scroll = 0;
            int nm2 = launcher_filter(match);
            g_launcher_sel = nm2 > 0 ? 0 : -1;
        }
    }
}

static int hit_launcher_button(int x, int y)
{
    int m = read_topbar_mode();
    if (m == 2) return 0;
    if (y < 8 || y >= 40) return 0;
    if (m == 1) return x >= 10 && x < 142;
    return x >= 10 && x < 210;
}

static void launcher_toggle(void)
{
    if (g_launcher_open) {
        g_launcher_open = 0;
        printf("[DESK-SHELL] launcher close\n");
        g_redraw = 1;
        return;
    }
    reload_ext_apps();
    g_launcher_open = 1;
    g_launcher_query[0] = 0;
    g_launcher_sel = 0;
    g_launcher_scroll = 0;
    if (g_sidebar_open) sidebar_set_open(0);
    int total = N_BUILTIN_APPS + g_ext_count;
    if (total <= 0) g_launcher_sel = -1;
    printf("[DESK-SHELL] launcher open apps=%d\n", total);
    g_redraw = 1;
}

#define ERR_DLG_W 500
#define ERR_DLG_H 210
#define ERR_OK_W 132
#define ERR_OK_H 36

static void runapp_dialog_geom(int *dx, int *dy, int *dw, int *dh)
{
    int w = ERR_DLG_W, h = ERR_DLG_H;
    if (w > (int)g_fw - 60) w = (int)g_fw - 60;
    if (h > (int)g_fh - 80) h = (int)g_fh - 80;
    if (w < 300) w = (int)g_fw > 300 ? 300 : (int)g_fw;
    int x = ((int)g_fw - w) / 2;
    int y = ((int)g_fh - h) / 2 - 16;
    if (y < 8) y = 8;
    if (x < 0) x = 0;
    *dx = x; *dy = y; *dw = w; *dh = h;
}

static int runapp_dialog_ok_hit(int px, int py)
{
    int x, y, w, h;
    runapp_dialog_geom(&x, &y, &w, &h);
    int bx = x + w - 28 - ERR_OK_W;
    int by = y + h - 26 - ERR_OK_H;
    return in_rect(px, py, bx, by, ERR_OK_W, ERR_OK_H);
}

static void runapp_dialog_dismiss(void)
{
    g_ext_err[0] = 0;
    /* 清空去重缓存：同一应用再次启动失败时仍弹出提示。 */
    g_ext_err_seen[0] = 0;
    g_redraw = 1;
    printf("[DESK-SHELL] runapp dialog dismissed\n");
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
            if (g_ext_err[0]) {
                if (ev.code == 27 || ev.code == '\n' || ev.code == '\r' || ev.code == 32)
                    runapp_dialog_dismiss();
                g_redraw = 1;
                continue;
            }
            if (g_launcher_open) {
                launcher_handle_key((int)ev.code);
                g_redraw = 1;
                continue;
            }
            int ti = top_visible_win();
            if (ti >= 0) {
                send_event_to_win(&g_wins[ti], HDESK_EV_KEY,
                                  (int)ev.code, 0, 0, (int)ev.buttons);
                g_redraw = 1;
            } else if (ev.code == 27 && g_sidebar_open) {
                sidebar_set_open(0);
                g_redraw = 1;
            } else if (ev.code == 32) {
                /* 空桌面空格：hpdesk 同源启动器入口。 */
                launcher_toggle();
            } else if (g_sidebar_open && sidebar_key_scroll((int)ev.code)) {
                g_redraw = 1;
            }
            /* 空桌面 ESC 不再退出桌面（最终桌面不允许误触退出）。 */
        } else if (ev.type == INPUT_UAPI_MOUSE) {
            g_cursor_x = ev.x;
            g_cursor_y = ev.y;
            int down = (ev.buttons & 1u) && !(g_prev_buttons & 1u);
            int up = !(ev.buttons & 1u) && (g_prev_buttons & 1u);
            g_prev_buttons = ev.buttons;

            if (g_ext_err[0]) {
                if (down && runapp_dialog_ok_hit(ev.x, ev.y)) runapp_dialog_dismiss();
                g_redraw = 1;
                continue;
            }

            if (g_launcher_open) {
                if (down) launcher_mouse_down(ev.x, ev.y);
                g_redraw = 1;
                continue;
            }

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
                /* hpdesk-style left sidebar overlay */
                if (!g_sidebar_open) {
                    if (in_rect(ev.x, ev.y, SIDE_X, SIDE_Y, 34, 78)) {
                        g_side_tab = 0;
                        g_side_scroll = 0;
                        sidebar_set_open(1);
                        g_redraw = 1;
                        continue;
                    }
                } else if (in_rect(ev.x, ev.y, SIDE_X, SIDE_Y, SIDE_W, SIDE_H)) {
                    if (in_rect(ev.x, ev.y, SIDE_X + SIDE_W - 40, SIDE_Y + 10, 32, 30)) {
                        sidebar_set_open(0);
                        g_redraw = 1;
                        continue;
                    }
                    if (in_rect(ev.x, ev.y, SIDE_X + 14, SIDE_Y + 12, 124, 32)) {
                        g_side_tab = 0;
                        g_side_scroll = 0;
                        g_redraw = 1;
                        continue;
                    }
                    if (in_rect(ev.x, ev.y, SIDE_X + 144, SIDE_Y + 12, 122, 32)) {
                        g_side_tab = 1;
                        g_side_scroll = 0;
                        g_redraw = 1;
                        continue;
                    }
                    if (sidebar_scrollbar_hit(ev.x, ev.y)) {
                        sidebar_scroll_to_y(ev.y);
                        printf("[DESK-SHELL] sidebar scroll=%d\n", g_side_scroll);
                        g_redraw = 1;
                        continue;
                    }
                    int tile = sidebar_tile_at(ev.x, ev.y);
                    if (tile >= 0) {
                        printf("[DESK-SHELL] app tile clicked idx=%d\n", tile);
                        launch_tile(tile);
                        sidebar_set_open(0);
                        g_redraw = 1;
                        continue;
                    }
                    continue;
                } else {
                    sidebar_set_open(0);
                    g_redraw = 1;
                }

                if (hit_launcher_button(ev.x, ev.y)) {
                    launcher_toggle();
                    continue;
                }

                if (hit_power_button(ev.x, ev.y)) {
                    if (g_exit_armed_until > g_loop_ticks) {
                        printf("[DESK-SHELL] power EXIT confirmed\n");
                        g_quit = 1;
                    } else {
                        g_exit_armed_until = g_loop_ticks + 300;
                        printf("[DESK-SHELL] power EXIT armed (click again within 3s)\n");
                    }
                    g_redraw = 1;
                    continue;
                }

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

                if (hit_window(ev.x, ev.y) < 0 && hit_weather_card(ev.x, ev.y)) {
                    g_sidebar_open = 1;
                    g_side_tab = 1;
                    g_redraw = 1;
                    continue;
                }

                int idx = hit_window(ev.x, ev.y);
                if (idx >= 0) {
                    raise_win(idx);
                    idx = top_visible_win();
                    shell_win_t *w = &g_wins[idx];
                    int rgt = w->x + w->w;
                    /* 标题栏圆形按钮：X 关闭 / 方框最大化 / 横线最小化 */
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
 * hpdesk-style ring3 desktop appearance
 * ----------------------------------------------------------------------- */
static int isqrt_i(int v)
{
    int r = 0;
    if (v < 0) return 0;
    while ((r + 1) * (r + 1) <= v) r++;
    return r;
}

static uint32_t blend_rgb(uint32_t dst, uint32_t src, int alpha)
{
    int ia = 255 - alpha;
    int dr = (int)((dst >> 16) & 0xFF), dg = (int)((dst >> 8) & 0xFF), db = (int)(dst & 0xFF);
    int sr = (int)((src >> 16) & 0xFF), sg = (int)((src >> 8) & 0xFF), sb = (int)(src & 0xFF);
    int r = (dr * ia + sr * alpha) / 255;
    int g = (dg * ia + sg * alpha) / 255;
    int b = (db * ia + sb * alpha) / 255;
    return ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
}

static int round_rect_inset(int ry, int h, int r)
{
    if (r <= 0) return 0;
    if (r > h / 2) r = h / 2;
    if (ry < r) {
        int d = r - 1 - ry;
        return r - isqrt_i(r * r - d * d);
    }
    int fb = h - 1 - ry;
    if (fb < r) {
        int d = r - 1 - fb;
        return r - isqrt_i(r * r - d * d);
    }
    return 0;
}

/* 1px 圆角描边（只画边缘，不覆盖内部），用于 hpdesk 胶囊顶栏/时钟岛。 */
static void draw_round_outline(hui_surf_t *s, int x, int y, int w, int h,
                               int r, uint32_t color)
{
    if (!s || !s->px || w <= 0 || h <= 0) return;
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    if (r < 0) r = 0;
    for (int ry = 0; ry < h; ry++) {
        int ins = round_rect_inset(ry, h, r);
        int x0 = x + ins, x1 = x + w - ins;
        int yy = y + ry;
        if (yy < 0 || yy >= s->h) continue;
        if (x0 < 0) x0 = 0;
        if (x1 > s->w) x1 = s->w;
        if (x0 >= x1) continue;
        if (ry == 0 || ry == h - 1) {
            hui_fill_rect(s, x0, yy, x1 - x0, 1, color);
        } else {
            uint32_t *row = s->px + (uint32_t)yy * (uint32_t)s->stride;
            row[x0] = color;
            row[x1 - 1] = color;
        }
    }
}

/* hpdesk 顶栏与时钟岛是两张独立 alpha=224/255 的合成层。
 * ring3 没有 compositor 层 API，这里用两块静态像素表面按同序合成：
 * hpdesk: 顶栏层 224 over 壁纸，时钟岛层 224 over 顶栏结果。 */
static uint32_t g_tb_layer_px[1008 * 40];
static uint32_t g_island_layer_px[160 * 40];

static void composite_layer_a(hui_surf_t *dst, const hui_surf_t *layer,
                              int ox, int oy, int alpha)
{
    if (!dst || !dst->px || !layer || !layer->px) return;
    for (int ly = 0; ly < layer->h; ly++) {
        int dy = oy + ly;
        if (dy < 0 || dy >= dst->h) continue;
        for (int lx = 0; lx < layer->w; lx++) {
            int dx = ox + lx;
            if (dx < 0 || dx >= dst->w) continue;
            uint32_t p = layer->px[ly * layer->stride + lx];
            if (!p) continue; /* 圆角外透明 */
            uint32_t *d = &dst->px[dy * dst->stride + dx];
            *d = blend_rgb(*d, p, alpha);
        }
    }
}

static void fill_round_rect_blend(hui_surf_t *s, int x, int y, int w, int h,
                                  int r, uint32_t color, int alpha)
{
    if (!s || !s->px || w <= 0 || h <= 0) return;
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    if (r < 0) r = 0;
    for (int ry = 0; ry < h; ry++) {
        int inset = 0;
        if (r > 0) {
            if (ry < r) {
                int d = r - 1 - ry;
                int ins = r - isqrt_i(r * r - d * d);
                if (ins > inset) inset = ins;
            }
            int from_b = h - 1 - ry;
            if (from_b < r) {
                int d = r - 1 - from_b;
                int ins = r - isqrt_i(r * r - d * d);
                if (ins > inset) inset = ins;
            }
        }
        int x0 = x + inset;
        int x1 = x + w - inset;
        int yy = y + ry;
        if (yy < 0 || yy >= s->h) continue;
        if (x0 < 0) x0 = 0;
        if (x1 > s->w) x1 = s->w;
        if (x0 >= x1) continue;
        uint32_t *row = s->px + (uint32_t)yy * (uint32_t)s->stride;
        for (int xx = x0; xx < x1; xx++)
            row[xx] = blend_rgb(row[xx], color, alpha);
    }
}

static void fill_round_rect(hui_surf_t *s, int x, int y, int w, int h,
                            int r, uint32_t color)
{
    if (!s || !s->px || w <= 0 || h <= 0) return;
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    if (r < 0) r = 0;
    for (int ry = 0; ry < h; ry++) {
        int inset = 0;
        if (r > 0) {
            if (ry < r) {
                int d = r - 1 - ry;
                int ins = r - isqrt_i(r * r - d * d);
                if (ins > inset) inset = ins;
            }
            int from_b = h - 1 - ry;
            if (from_b < r) {
                int d = r - 1 - from_b;
                int ins = r - isqrt_i(r * r - d * d);
                if (ins > inset) inset = ins;
            }
        }
        hui_fill_rect(s, x + inset, y + ry, w - inset * 2, 1, color);
    }
}

static void fill_circle(hui_surf_t *s, int cx, int cy, int r, uint32_t color)
{
    if (!s || !s->px || r <= 0) return;
    for (int dy = -r; dy <= r; dy++) {
        int dx = isqrt_i(r * r - dy * dy);
        hui_fill_rect(s, cx - dx, cy + dy, dx * 2 + 1, 1, color);
    }
}

static void draw_card(int x, int y, int w, int h, int r,
                      uint32_t fill, uint32_t border, int shadow)
{
    if (shadow) fill_round_rect_blend(&g_surf, x + 4, y + 6, w, h, r, 0x000000, 48);
    fill_round_rect(&g_surf, x - 1, y - 1, w + 2, h + 2, r + 1, border);
    fill_round_rect(&g_surf, x, y, w, h, r, fill);
}

static uint32_t lerp_rgb(uint32_t a, uint32_t b, int t)
{
    if (t < 0) t = 0;
    if (t > 256) t = 256;
    int ar = (int)((a >> 16) & 0xFF), ag = (int)((a >> 8) & 0xFF), ab = (int)(a & 0xFF);
    int br = (int)((b >> 16) & 0xFF), bg = (int)((b >> 8) & 0xFF), bb = (int)(b & 0xFF);
    int r = (ar * (256 - t) + br * t) >> 8;
    int g = (ag * (256 - t) + bg * t) >> 8;
    int bl = (ab * (256 - t) + bb * t) >> 8;
    return ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)bl;
}

static void load_pal(int theme)
{
    if (theme == 2) {
        g_pal.topbar = 0x00211F26u; g_pal.topfg = 0x00F0EBE0u;
        g_pal.side = 0x0026232Bu; g_pal.sidefg = 0x00F0EBE0u;
        g_pal.sidemuted = 0x00AFA6B8u; g_pal.sideborder = 0x00423A48u;
        g_pal.accent = 0x00C9A96Eu; g_pal.tile = 0x003B3342u;
        g_pal.tilehot = 0x004C4254u; g_pal.tileglyph = 0x00F0EBE0u;
        g_pal.window = 0x001F1D24u; g_pal.title = 0x002A2530u;
        g_pal.titleunf = 0x00242029u; g_pal.border = 0x00463D4Fu;
        g_pal.text = 0x00F0EBE0u; g_pal.muted = 0x00B0A6B8u;
        g_pal.btn = 0x00332D3Bu; g_pal.btnhot = 0x00473E52u;
        g_pal.err = 0x00D05A4Au; g_pal.ok = 0x0058B070u;
        g_pal.shadow = 0x00000000u;
        g_pal.bg = 0x00161B20u;
    } else if (theme == 3) {
        g_pal.topbar = 0x00F0E0C7u; g_pal.topfg = 0x00402D1Eu;
        g_pal.side = 0x00FBF3E6u; g_pal.sidefg = 0x00402D1Eu;
        g_pal.sidemuted = 0x008E7358u; g_pal.sideborder = 0x00DCC5A3u;
        g_pal.accent = 0x00A56830u; g_pal.tile = 0x00C58B4Eu;
        g_pal.tilehot = 0x00D9A467u; g_pal.tileglyph = 0x00FFF8ECu;
        g_pal.window = 0x00FFF9F0u; g_pal.title = 0x00EAD9C0u;
        g_pal.titleunf = 0x00DEC8AAu; g_pal.border = 0x00D0B38Bu;
        g_pal.text = 0x00402D1Eu; g_pal.muted = 0x008E7358u;
        g_pal.btn = 0x00EAD7BCu; g_pal.btnhot = 0x00D6B88Fu;
        g_pal.err = 0x00B24A3Cu; g_pal.ok = 0x005A8C5Au;
        g_pal.shadow = 0x0020150Cu;
        g_pal.bg = 0x00523A2Au;
    } else {
        /* hpdesk 0.69.3 light warm theme (default) */
        g_pal.topbar = 0x00E8DFD0u; g_pal.topfg = 0x003D3226u;
        g_pal.side = 0x00FAF6EEu; g_pal.sidefg = 0x005C4A32u;
        g_pal.sidemuted = 0x008A7A66u; g_pal.sideborder = 0x00D4C8B0u;
        g_pal.accent = 0x00A87F42u; g_pal.tile = 0x00C9A96Eu;
        g_pal.tilehot = 0x00D8B982u; g_pal.tileglyph = 0x00FAF6EEu;
        g_pal.window = 0x00FAF6EEu; g_pal.title = 0x00E8DFD0u;
        g_pal.titleunf = 0x00D9CCB8u; g_pal.border = 0x00C9B99Cu;
        g_pal.text = 0x003D3226u; g_pal.muted = 0x008A7A66u;
        g_pal.btn = 0x00EFE6D7u; g_pal.btnhot = 0x00DCC9A8u;
        g_pal.err = 0x00B24A3Cu; g_pal.ok = 0x005A8C5Au;
        g_pal.shadow = 0x001B2F35u;
        g_pal.bg = 0x001B3D46u;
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

static int read_digit_file(const char *path, int lo, int hi, int def)
{
    int fd = open(path, 0);
    if (fd < 0) return def;
    char c = 0;
    int n = read(fd, &c, 1);
    close(fd);
    if (n == 1 && c >= '0' + lo && c <= '0' + hi) return c - '0';
    return def;
}

/* hpdesk sidebar_collapsed 同义持久化：/data/k2_sidebar_open 0(收起)/1(展开)。 */
static int read_sidebar_open(void)
{
    return read_digit_file("/data/k2_sidebar_open", 0, 1, 0);
}

static void sidebar_set_open(int v)
{
    v = v ? 1 : 0;
    write_small_file("/data/k2_sidebar_open", v ? "1" : "0");
    if (g_sidebar_open == v) return;
    g_sidebar_open = v;
    if (v) { g_side_tab = 0; }
    printf("[DESK-SHELL] sidebar %s (persist=%d)\n", v ? "open" : "close", v);
    g_redraw = 1;
}

static int read_wallpaper(void)
{
    return read_digit_file("/data/k2_wallpaper", 0, 5, 0);
}

static int read_wallpaper_layout(void)
{
    return read_digit_file("/data/k2_wallpaper_layout", 0, 4, 0);
}

/* 壁纸编号在 S2b③b 对齐 hpdesk：0..2=PNG、3=DUSK、4=OCEAN、5=SOLID。
 * 旧 S2b 的编号（0=DEFAULT,1=DUSK,2=OCEAN,3=SUNRISE,4=FOREST,5=SOLID）
 * 只在没有 /data/k2_wp_schema 标记时做一次迁移；全新镜像构建时写入标记 2。 */
static void ensure_wallpaper_schema(void)
{
    int fd = open("/data/k2_wp_schema", 0);
    if (fd >= 0) { close(fd); return; }
    fd = open("/data/k2_wallpaper", 0);
    if (fd >= 0) {
        char c = 0;
        int n = read(fd, &c, 1);
        close(fd);
        int old = (n == 1 && c >= '0' && c <= '5') ? c - '0' : 0;
        int nw = old;
        if (old == 1) nw = 3;          /* 旧 DUSK -> 新 DUSK */
        else if (old == 2) nw = 4;     /* 旧 OCEAN -> 新 OCEAN */
        else if (old == 3 || old == 4) nw = 0; /* 临时 SUNRISE/FOREST -> DEFAULT PNG */
        write_digit_file("/data/k2_wallpaper", nw);
        printf("[DESK-SHELL] wallpaper schema 1->2 old=%d new=%d\n", old, nw);
    }
    write_digit_file("/data/k2_wp_schema", 2);
}

static int read_topbar_mode(void)
{
    return read_digit_file("/data/k2_topbar", 0, 2, 0);
}

static int topbar_inset(void)
{
    return read_topbar_mode() == 2 ? 8 : TOPBAR_H;
}

static wp_png_image_t g_wp_img;
static int g_wp_img_style = -1;
static int g_wp_img_ok;

static int ensure_png_source(int style)
{
    if (style < 0 || style > 2) return 0;
    if (g_wp_img_style != style) {
        g_wp_img_style = style;
        g_wp_img_ok = 0;
        int rc = wp_png_decode_file(g_wp_png_paths[style], &g_wp_img);
        if (rc == 0) {
            g_wp_img_ok = 1;
            printf("[DESK-SHELL] wallpaper PNG style=%s path=%s ok %dx%d ch=%d\n",
                   g_wp_names[style], g_wp_png_paths[style],
                   g_wp_img.width, g_wp_img.height, g_wp_img.channels);
        } else {
            printf("[DESK-SHELL] wallpaper PNG style=%s path=%s rc=%d fallback=gradient\n",
                   g_wp_names[style], g_wp_png_paths[style], rc);
        }
    }
    return g_wp_img_ok;
}

/* 旧程序化壁纸：作为 PNG 失败回退与 DUSK/OCEAN 预设的同一套源像素接口。 */
static uint32_t wp_gradient_rgb(int theme, int u, int v)
{
    uint32_t c00 = 0x0E3644u, c10 = 0x1C4954u, c01 = 0x14424Cu, c11 = 0x546452u;
    if (theme == 2) { c00 = 0x10161Bu; c10 = 0x1B242Au; c01 = 0x161D22u; c11 = 0x3A3028u; }
    else if (theme == 3) { c00 = 0x3D2B21u; c10 = 0x5A3E2Bu; c01 = 0x4B3325u; c11 = 0x9A744Au; }
    uint32_t top = lerp_rgb(c00, c10, u);
    uint32_t bot = lerp_rgb(c01, c11, u);
    return lerp_rgb(top, bot, v);
}

/* u/v 使用 0..1024 的连续坐标，放大到屏幕时渐变/落日边缘不会出现 8-bit 台阶。 */
static uint32_t wp_proc_rgb(int style, int theme, int u, int v)
{
    int u8 = u >> 2, v8 = v >> 2;
    if (style == 3) {
        /* DUSK: 紫→橙天空 + 落日 */
        int dx = (u - 512) * 16 / 9;
        int dy = v - 768;
        if (dx * dx + dy * dy < 168 * 168) return 0x00FFD680u;
        return lerp_rgb(0x002B1B3Du, 0x00E8834Au, v8);
    }
    if (style == 4) return lerp_rgb(0x000B3B4Fu, 0x00123E7Cu, v8);
    return wp_gradient_rgb(theme, u8, v8);
}

static void wp_source_dims(int style, int *sw, int *sh)
{
    if (style >= 0 && style <= 2 && ensure_png_source(style)) {
        *sw = g_wp_img.width;
        *sh = g_wp_img.height;
    } else {
        /* 程序化预设与失败回退使用 512x288（16:9）虚拟源图。 */
        *sw = 512;
        *sh = 288;
    }
    if (*sw < 1) *sw = 1;
    if (*sh < 1) *sh = 1;
}

static uint32_t wp_rgb_at_source(int style, int theme, int sx, int sy, int sw, int sh)
{
    if (sx < 0) sx = 0;
    if (sy < 0) sy = 0;
    if (sx >= sw) sx = sw - 1;
    if (sy >= sh) sy = sh - 1;
    if (style >= 0 && style <= 2 && g_wp_img_ok && g_wp_img_style == style)
        return wp_png_rgb_at(&g_wp_img, sx, sy);
    int u = sw > 1 ? sx * 1023 / (sw - 1) : 0;
    int v = sh > 1 ? sy * 1023 / (sh - 1) : 0;
    return wp_proc_rgb(style, theme, u, v);
}

static void build_bg_cache(int theme, int style, int layout, int w, int h)
{
    if (style == 5) {
        for (int i = 0; i < w * h; i++) g_bg_cache[i] = g_pal.bg;
        g_bg_cache_theme = theme; g_bg_cache_wp = style;
        g_bg_cache_layout = layout; g_bg_cache_w = w; g_bg_cache_h = h;
        return;
    }

    int sw = 512, sh = 288;
    wp_source_dims(style, &sw, &sh);
    int dw = w, dh = h, dx = 0, dy = 0;
    int stretch = 0, tile = 0;
    if (layout == 2) {
        stretch = 1; /* STRETCH: 非等比铺满全屏 */
    } else if (layout == 3) {
        tile = 1;    /* TILE: 源图原始尺寸重复平铺 */
    } else if (layout == 4) {
        dw = sw; dh = sh; dx = (w - dw) / 2; dy = (h - dh) / 2; /* CENTER: 原始尺寸居中 */
    } else if (layout == 0) {
        /* FILL: 等比覆盖全屏，多余部分居中裁剪 */
        if ((long)w * sh >= (long)h * sw) { dw = w; dh = (int)((long)sh * w / sw); }
        else { dh = h; dw = (int)((long)sw * h / sh); }
        if (dw < 1) dw = 1;
        if (dh < 1) dh = 1;
        dx = (w - dw) / 2; dy = (h - dh) / 2;
    } else {
        /* FIT: 等比完整入屏，四周/上下留主题底色 */
        if ((long)w * sh >= (long)h * sw) { dh = h; dw = (int)((long)sw * h / sh); }
        else { dw = w; dh = (int)((long)sh * w / sw); }
        if (dw < 1) dw = 1;
        if (dh < 1) dh = 1;
        dx = (w - dw) / 2; dy = (h - dh) / 2;
    }

    int png_ok = (style >= 0 && style <= 2 && ensure_png_source(style));
    if (png_ok) {
        /* PNG 图片：逐像素采样源图（最近邻）；缓存只建一次，不逐帧解码。 */
        static int16_t xmap[4096];
        int cw = w <= 4096 ? w : 4096;
        for (int x = 0; x < cw; x++) {
            int sx;
            if (stretch) sx = (int)((long)x * sw / w);
            else if (tile) sx = x % sw;
            else sx = (int)((long)(x - dx) * sw / dw);
            if (sx < 0 || sx >= sw) xmap[x] = -1;
            else xmap[x] = (int16_t)sx;
        }
        for (int y = 0; y < h; y++) {
            uint32_t *row = g_bg_cache + y * w;
            int sy;
            if (stretch) sy = (int)((long)y * sh / h);
            else if (tile) sy = y % sh;
            else sy = (int)((long)(y - dy) * sh / dh);
            int y_ok = sy >= 0 && sy < sh;
            for (int x = 0; x < w; x++) {
                if (x >= cw) { row[x] = g_pal.bg; continue; }
                int sx = xmap[x];
                if (!y_ok || sx < 0) row[x] = g_pal.bg;
                else row[x] = wp_png_rgb_at(&g_wp_img, sx, sy);
            }
        }
    } else {
        /* 程序化渐变/落日与 PNG 失败回退：直接按 0..255 归一化坐标算色，
         * 放大到屏幕时不会出现 512x288 虚拟源图的像素台阶。 */
        for (int y = 0; y < h; y++) {
            uint32_t *row = g_bg_cache + y * w;
            int y_ok = 1, v = 0;
            if (stretch) {
                v = h > 1 ? y * 1023 / (h - 1) : 0;
            } else if (tile) {
                v = sh > 1 ? (y % sh) * 1023 / (sh - 1) : 0;
            } else {
                int yy = y - dy;
                if (yy < 0 || yy >= dh) y_ok = 0;
                else v = dh > 1 ? yy * 1023 / (dh - 1) : 0;
            }
            for (int x = 0; x < w; x++) {
                int x_ok = 1, u = 0;
                if (stretch) {
                    u = w > 1 ? x * 1023 / (w - 1) : 0;
                } else if (tile) {
                    u = sw > 1 ? (x % sw) * 1023 / (sw - 1) : 0;
                } else {
                    int xx = x - dx;
                    if (xx < 0 || xx >= dw) x_ok = 0;
                    else u = dw > 1 ? xx * 1023 / (dw - 1) : 0;
                }
                if (!x_ok || !y_ok) row[x] = g_pal.bg;
                else row[x] = wp_proc_rgb(style, theme, u, v);
            }
        }
    }
    g_bg_cache_theme = theme;
    g_bg_cache_wp = style;
    g_bg_cache_layout = layout;
    g_bg_cache_w = w;
    g_bg_cache_h = h;
}

static void draw_wallpaper(int theme)
{
    int w = (int)g_fw, h = (int)g_fh;
    if (w <= 0 || h <= 0) return;
    int style = read_wallpaper();
    int layout = read_wallpaper_layout();
    static int logged_wp = -1, logged_layout = -1;
    if (style != logged_wp || layout != logged_layout) {
        printf("[DESK-SHELL] wallpaper=%s(%d) layout=%s(%d)\n",
               g_wp_names[style], style, g_wp_layout_names[layout], layout);
        logged_wp = style;
        logged_layout = layout;
    }
    if (w * h <= BG_CACHE_MAX_PIXELS) {
        if (g_bg_cache_theme != theme || g_bg_cache_wp != style ||
            g_bg_cache_layout != layout || g_bg_cache_w != w || g_bg_cache_h != h)
            build_bg_cache(theme, style, layout, w, h);
        for (int y = 0; y < h; y++) {
            uint32_t *drow = g_surf.px + (uint32_t)y * (uint32_t)g_surf.stride;
            const uint32_t *srow = g_bg_cache + y * w;
            for (int x = 0; x < w; x++) drow[x] = srow[x];
        }
    } else {
        uint32_t base = g_pal.bg;
        if (style != 5) {
            int sw = 512, sh = 288;
            wp_source_dims(style, &sw, &sh);
            base = wp_rgb_at_source(style, theme, sw / 2, sh / 2, sw, sh);
        }
        hui_fill_rect(&g_surf, 0, 0, w, h, base);
    }
}

/* ---- civil time (RTC seconds are local wall clock; no timezone shift) ---- */
static void civil_from_days(int64_t z, int *yy, int *mm, int *dd)
{
    z += 719468;
    int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    unsigned doe = (unsigned)(z - era * 146097);
    unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int y = (int)yoe + (int)era * 400;
    unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    unsigned mp = (5 * doy + 2) / 153;
    unsigned d = doy - (153 * mp + 2) / 5 + 1;
    unsigned m = mp + (mp < 10 ? 3 : -9);
    y += (m <= 2);
    *yy = y; *mm = (int)m; *dd = (int)d;
}

static int clock_valid(void) { return g_now_sec >= 946684800ULL; }

static void clock_hhmm(char *out)
{
    if (!clock_valid()) {
        out[0] = '-'; out[1] = '-'; out[2] = ':'; out[3] = '-'; out[4] = '-'; out[5] = 0;
        return;
    }
    int sec = (int)(g_now_sec % 86400ULL);
    int hh = sec / 3600, mi = (sec % 3600) / 60;
    out[0] = (char)('0' + hh / 10); out[1] = (char)('0' + hh % 10);
    out[2] = ':';
    out[3] = (char)('0' + mi / 10); out[4] = (char)('0' + mi % 10);
    out[5] = 0;
}

static void clock_date(char *out, int cap)
{
    int pos = 0;
    if (!clock_valid()) {
        append_str(out, &pos, cap, "HEPUOS DESKTOP");
        return;
    }
    static const char *const wd[7] = {
        "Sunday", "Monday", "Tuesday", "Wednesday",
        "Thursday", "Friday", "Saturday"
    };
    static const char *const mo[12] = {
        "January", "February", "March", "April", "May", "June",
        "July", "August", "September", "October", "November", "December"
    };
    int64_t days = (int64_t)(g_now_sec / 86400ULL);
    int y, m, d;
    civil_from_days(days, &y, &m, &d);
    int w = (int)((days + 4) % 7);
    if (w < 0) w += 7;
    /* hpdesk hs_date_label 英文顺序: "December 19, Saturday" */
    append_str(out, &pos, cap, mo[(m - 1) % 12]);
    append_str(out, &pos, cap, " ");
    append_int(out, &pos, cap, d);
    append_str(out, &pos, cap, ", ");
    append_str(out, &pos, cap, wd[w]);
}

static int update_clock(void)
{
    uint64_t now = time();
    g_now_sec = now;
    int minute = clock_valid() ? (int)((now % 86400ULL) / 60ULL) : -1;
    if (minute != g_clock_minute) {
        g_clock_minute = minute;
        return 1;
    }
    return 0;
}

/* ---- icons: hpdesk 同源 64x64 状态位图 + 32x32 应用图标 ---- */
static uint32_t hp_accent(void)
{
    /* hpdesk 浅暖主题 accent=#C9A96E；theme2 仍保持金色强调。 */
    return read_theme() == 2 ? 0x00C9A96Eu : g_pal.tile;
}

static void draw_topbar_compact(void)
{
    int fw = (int)g_fw;
    char tb[8];
    clock_hhmm(tb);
    int margin = 10, bar_top = 8, bar_h = 32;

    /* 左胶囊：三圆点 + HEPU（S1/S2b 三胶囊风格，改为主题同步）。 */
    int lw = 132;
    fill_round_rect_blend(&g_surf, margin + 2, bar_top + 3, lw, bar_h, 16,
                          0x000000, 36);
    hui_surf_t left = { g_tb_layer_px, lw, bar_h, lw };
    memset(g_tb_layer_px, 0, (size_t)lw * (size_t)bar_h * sizeof(uint32_t));
    fill_round_rect(&left, 0, 0, lw, bar_h, 16, g_pal.topbar);
    draw_round_outline(&left, 0, 0, lw, bar_h, 16, g_pal.sideborder);
    uint32_t accent = hp_accent();
    fill_circle(&left, 17, 16, 4, accent);
    fill_circle(&left, 34, 16, 4, g_pal.sideborder);
    fill_circle(&left, 51, 16, 4, g_pal.sideborder);
    hui_draw_text_center_px(&left, 64, (bar_h - 12) / 2, 58, "HEPU", 12,
                            g_pal.topfg);
    composite_layer_a(&g_surf, &left, margin, bar_top, 224);

    /* 中胶囊：独立时钟岛。 */
    int cw = 132;
    int cx = (fw - cw) / 2;
    fill_round_rect_blend(&g_surf, cx + 2, bar_top + 3, cw, bar_h, 16,
                          0x000000, 36);
    hui_surf_t isl = { g_island_layer_px, cw, bar_h, cw };
    memset(g_island_layer_px, 0, (size_t)cw * (size_t)bar_h * sizeof(uint32_t));
    fill_round_rect(&isl, 0, 0, cw, bar_h, 16, g_pal.topbar);
    draw_round_outline(&isl, 0, 0, cw, bar_h, 16, g_pal.sideborder);
    hui_draw_text_center_px(&isl, 0, (bar_h - 20) / 2, cw, tb, 20, g_pal.topfg);
    composite_layer_a(&g_surf, &isl, cx, bar_top, 224);

    /* 右胶囊：wifi / speaker / gear / power，24px hpdesk 位图。 */
    int rw = 154, rx = fw - margin - rw;
    fill_round_rect_blend(&g_surf, rx + 2, bar_top + 3, rw, bar_h, 16,
                          0x000000, 36);
    hui_surf_t right = { g_tb_layer_px, rw, bar_h, rw };
    memset(g_tb_layer_px, 0, (size_t)rw * (size_t)bar_h * sizeof(uint32_t));
    fill_round_rect(&right, 0, 0, rw, bar_h, 16, g_pal.topbar);
    draw_round_outline(&right, 0, 0, rw, bar_h, 16, g_pal.sideborder);
    int icon_size = 24, icon_y = (bar_h - icon_size) / 2;
    int wifi_x = 11, speaker_x = 47, gear_x = 83, power_x = 119;
    int hotp = hit_power_button(g_cursor_x, g_cursor_y);
    int armed = g_exit_armed_until > g_loop_ticks;
    uint32_t pbg = armed ? g_pal.err : (hotp ? g_pal.btnhot : g_pal.topbar);
    if (armed || hotp)
        fill_circle(&right, power_x + icon_size / 2, icon_y + icon_size / 2,
                    12, pbg);
    hui_icon_bmp64(&right, power_x, icon_y, icon_size,
                   armed ? 0x00FFFFFFu : g_pal.topfg, pbg, hs_ico64_power64);
    hui_icon_bmp64(&right, gear_x, icon_y, icon_size, g_pal.topfg,
                   g_pal.topbar, hs_ico64_gear64);
    hui_icon_bmp64(&right, speaker_x, icon_y, icon_size, g_pal.topfg,
                   g_pal.topbar, hs_ico64_speaker64);
    hui_icon_bmp64(&right, wifi_x, icon_y, icon_size, g_pal.topfg,
                   g_pal.topbar, hs_ico64_wifi64);
    composite_layer_a(&g_surf, &right, rx, bar_top, 224);

    if (armed) {
        int bw = 190;
        int bx = (fw - bw) / 2;
        draw_card(bx, TOPBAR_H + 4, bw, 26, 13, g_pal.err, g_pal.err, 1);
        hui_draw_text_center_px(&g_surf, bx, TOPBAR_H + 11, bw,
                                "Click power to exit", 12, 0x00FFFFFFu);
    }
}

static void draw_topbar(void)
{
    int top_mode = read_topbar_mode();
    static int logged_topbar = -1;
    if (top_mode != logged_topbar) {
        printf("[DESK-SHELL] topbar=%s(%d)\n", g_topbar_names[top_mode], top_mode);
        logged_topbar = top_mode;
    }
    if (top_mode == 2) return;
    if (top_mode == 1) { draw_topbar_compact(); return; }
    int fw = (int)g_fw;
    char tb[8];
    clock_hhmm(tb);

    /* hpdesk 0.69.3: 顶栏为整条 1004x32 悬浮圆角胶囊 (x10,y8,r18)，
     * 以 224/255 不透明度合成到壁纸上；内容（工作区指示/状态图标）
     * 也画在同一层里再合成，所以金色强调会像 hpdesk 一样被压暗。 */
    int margin = 10, bar_top = 8, bar_w = fw - 2 * margin, bar_h = 32;
    hui_surf_t layer = { g_tb_layer_px, bar_w, bar_h, bar_w };
    memset(g_tb_layer_px, 0, (size_t)bar_w * (size_t)bar_h * sizeof(uint32_t));
    fill_round_rect(&layer, 0, 0, bar_w, bar_h, 18, g_pal.topbar);
    draw_round_outline(&layer, 0, 0, bar_w, bar_h, 18, g_pal.sideborder);

    uint32_t accent = hp_accent();
    int ws_x = 16;
    for (int i = 0; i < 4; i++) {
        int dw = (i == 0) ? 20 : 8;
        int dh = 8;
        int dy = (bar_h - dh) / 2;
        fill_round_rect(&layer, ws_x, dy, dw, dh, 4,
                        i == 0 ? accent : g_pal.sideborder);
        ws_x += dw + 12;
    }
    /* S2c 启动器入口提示：FULL 顶栏左区可点开程序启动器（hpdesk 空格入口同源）。 */
    {
        int hotl = hit_launcher_button(g_cursor_x, g_cursor_y);
        uint32_t lc = hotl ? accent : g_pal.topfg;
        hui_draw_text_px(&layer, 116, 11, "APPS", 11, lc);
    }

    /* 右侧状态区：hpdesk slot 几何 power/gear/speaker/wifi，24px 位图。 */
    int icon_size = 24;
    int icon_y = (bar_h - icon_size) / 2;
    int power_x = fw - margin - 14 - icon_size - margin; /* 层内坐标 */
    int gear_x = power_x - (10 + icon_size);
    int speaker_x = gear_x - (10 + icon_size);
    int wifi_x = speaker_x - (10 + icon_size);
    int hotp = hit_power_button(g_cursor_x, g_cursor_y);
    int armed = g_exit_armed_until > g_loop_ticks;
    int pcx = power_x + icon_size / 2;
    int pcy = icon_y + icon_size / 2;
    uint32_t pbg = armed ? g_pal.err : (hotp ? g_pal.btnhot : g_pal.topbar);
    if (armed || hotp) fill_circle(&layer, pcx, pcy, 12, pbg);
    hui_icon_bmp64(&layer, power_x, icon_y, icon_size,
                   armed ? 0x00FFFFFFu : g_pal.topfg, pbg, hs_ico64_power64);
    hui_icon_bmp64(&layer, gear_x, icon_y, icon_size, g_pal.topfg,
                   g_pal.topbar, hs_ico64_gear64);
    hui_icon_bmp64(&layer, speaker_x, icon_y, icon_size, g_pal.topfg,
                   g_pal.topbar, hs_ico64_speaker64);
    hui_icon_bmp64(&layer, wifi_x, icon_y, icon_size, g_pal.topfg,
                   g_pal.topbar, hs_ico64_wifi64);
    composite_layer_a(&g_surf, &layer, margin, bar_top, 224);

    /* 中央时钟岛：120x28，独立 224/255 层压在顶栏之上 -> 更亮一档。 */
    int iw = 120, ih = 28;
    int ix = (fw - iw) / 2;
    int iy = bar_top + (bar_h - ih) / 2;
    fill_round_rect_blend(&g_surf, ix + 2, iy + 3, iw, ih, 15, 0x000000, 36);
    hui_surf_t isl = { g_island_layer_px, iw, ih, iw };
    memset(g_island_layer_px, 0, (size_t)iw * (size_t)ih * sizeof(uint32_t));
    fill_round_rect(&isl, 0, 0, iw, ih, 15, g_pal.topbar);
    draw_round_outline(&isl, 0, 0, iw, ih, 15, g_pal.sideborder);
    hui_draw_text_center_px(&isl, 0, (ih - 20) / 2, iw, tb, 20, g_pal.topfg);
    composite_layer_a(&g_surf, &isl, ix, iy, 224);

    if (armed) {
        int bw = 190;
        int bx = (fw - bw) / 2;
        draw_card(bx, TOPBAR_H + 4, bw, 26, 13, g_pal.err, g_pal.err, 1);
        hui_draw_text_center_px(&g_surf, bx, TOPBAR_H + 11, bw,
                                "Click power to exit", 12, 0x00FFFFFFu);
    }
}

static void draw_desktop_clock(void)
{
    char tb[8], date[64];
    clock_hhmm(tb);
    clock_date(date, sizeof(date));
    int theme = read_theme();
    /* hpdesk config: clock_x=380, clock_y=200, 但桌面时钟钳在屏宽 1/8；
     * clock_font_size=48, date_font_size=20, date 位于 clock_y+85。 */
    int cx = 380;
    if (cx > (int)g_fw / 8) cx = (int)g_fw / 8;
    if (cx < 20) cx = 20;
    int cy = 200;
    uint32_t clock_col = (theme == 2) ? 0x00C9A96Eu : hp_accent();
    uint32_t date_col = (theme == 2) ? 0x00F1E5CFu : 0x005C4A32u;
    hui_draw_text_px(&g_surf, cx, cy, tb, 48, clock_col);
    hui_draw_text_px(&g_surf, cx + 10, cy + 85, date, 20, date_col);
}

static const uint32_t *app_icon_bits(int idx)
{
    if (idx >= 0 && idx < N_BUILTIN_APPS) return g_app_icons[idx];
    return hs_ico_grid_all; /* 外部 HUG3 / store 应用，对应 hpdesk Game/Store 图标 */
}

static void draw_sidebar_label(int x, int y, int w, const char *name, int hot)
{
    char l1[20], l2[20];
    int n1 = 0, n2 = 0, len = 0, sp = -1;
    while (name[len] && len < 48) {
        if (name[len] == ' ' && sp < 0) sp = len;
        len++;
    }
    if (sp > 0 && len > 10) {
        for (int i = 0; i < sp && n1 < 19; i++) l1[n1++] = name[i];
        for (int i = sp + 1; name[i] && n2 < 19; i++) l2[n2++] = name[i];
    } else {
        for (int i = 0; i < len && n1 < 19; i++) l1[n1++] = name[i];
    }
    l1[n1] = 0; l2[n2] = 0;
    uint32_t col = hot ? g_pal.accent : g_pal.sidefg;
    hui_draw_text_center_px(&g_surf, x, y, w, l1, 10, col);
    if (l2[0]) hui_draw_text_center_px(&g_surf, x, y + 16, w, l2, 10, col);
}

static void draw_sidebar(void)
{
    int hx = SIDE_X, hy = SIDE_Y;
    if (!g_sidebar_open) {
        int hot = in_rect(g_cursor_x, g_cursor_y, hx - 2, hy - 2, 36, 78);
        draw_card(hx, hy, 30, 72, 12, hot ? g_pal.tilehot : g_pal.side,
                  g_pal.sideborder, 1);
        hui_draw_text_center_px(&g_surf, hx, hy + 26, 30, ">", 16, g_pal.sidefg);
        return;
    }

    draw_card(hx, hy, SIDE_W, SIDE_H, 16, g_pal.side, g_pal.sideborder, 1);

    /* hpdesk tab 几何: x=sx+12 + i*114, w=110, h=28, radius 8, font 14。 */
    int tab_y = hy + 12;
    int tab_w = (SIDE_W - 24 - 28) / 2;
    int tab_h = 28;
    uint32_t accent = hp_accent();
    for (int i = 0; i < 2; i++) {
        int tx = hx + 12 + i * tab_w;
        int tw = tab_w - 4;
        int on = (g_side_tab == i);
        uint32_t bg = on ? accent : g_pal.topbar;
        uint32_t fg = g_pal.sidefg;
        if (on) fg = (read_theme() == 3) ? 0x00FFFFFFu : 0x00003544u;
        fill_round_rect(&g_surf, tx, tab_y, tw, tab_h, 8, bg);
        hui_draw_text_center_px(&g_surf, tx, tab_y + 7, tw,
                                i == 0 ? "Apps" : "Weather", 14, fg);
    }

    /* hpdesk 收起按钮: 20x20, radius 6, "<" 13px。 */
    int cbx = hx + SIDE_W - 26, cby = tab_y + 4;
    int hotc = in_rect(g_cursor_x, g_cursor_y, cbx, cby, 20, 20);
    fill_round_rect(&g_surf, cbx, cby, 20, 20, 6,
                    hotc ? g_pal.btnhot : g_pal.topbar);
    hui_draw_text_center_px(&g_surf, cbx, cby + 3, 20, "<", 13, g_pal.sidefg);

    if (g_side_tab == 0) {
        /* hpdesk: title "Applications" 18px, 网格 80x88 步进, 48x48 图标块,
         * 32x32 同源位图 @ (ax+8, ay+8), 标签 10px @ ay+54。 */
        hui_draw_text_px(&g_surf, hx + 20, hy + 52, "Applications", 18,
                         g_pal.sidefg);
        sidebar_clamp_scroll();
        int n = tile_count();
        int slots = APP_COLS * APP_ROWS;
        for (int slot = 0; slot < slots; slot++) {
            int i = g_side_scroll * APP_COLS + slot;
            if (i >= n) break;
            int cx, cy, cw, ch;
            sidebar_slot_rect(slot, &cx, &cy, &cw, &ch);
            (void)cw; (void)ch;
            const char *name = (i < N_BUILTIN_APPS) ? g_app_labels[i]
                                                     : g_ext[i - N_BUILTIN_APPS].name;
            int hot = in_rect(g_cursor_x, g_cursor_y, cx, cy, APP_ICON_SZ, 70);
            if (hot)
                fill_round_rect_blend(&g_surf, cx - 6, cy - 6, 60, 60, 14,
                                      accent, 26);
            uint32_t tile = hot ? g_pal.tilehot : g_pal.tile;
            fill_round_rect(&g_surf, cx, cy, APP_ICON_SZ, APP_ICON_SZ, 10, tile);
            hui_icon_bmp(&g_surf, cx + 8, cy + 8, 32, g_pal.tileglyph,
                         app_icon_bits(i));
            draw_sidebar_label(cx, cy + 54, APP_ICON_SZ, name, hot);
        }
        int maxs = sidebar_max_scroll();
        if (maxs > 0) {
            int rows = sidebar_rows();
            int thumb_h = SIDE_SB_H * APP_ROWS / rows;
            if (thumb_h < 28) thumb_h = 28;
            int thumb_y = SIDE_SB_Y +
                          (SIDE_SB_H - thumb_h) * g_side_scroll / maxs;
            fill_round_rect(&g_surf, SIDE_SB_X, SIDE_SB_Y, SIDE_SB_W,
                            SIDE_SB_H, 3, g_pal.btn);
            fill_round_rect(&g_surf, SIDE_SB_X, thumb_y, SIDE_SB_W,
                            thumb_h, 3, accent);
        }
    } else {
        hui_draw_text_px(&g_surf, hx + 20, hy + 52, "Weather", 18, accent);
        /* cloud glyph */
        fill_circle(&g_surf, hx + 112, hy + 138, 28, g_pal.tile);
        fill_circle(&g_surf, hx + 150, hy + 128, 34, g_pal.tile);
        fill_circle(&g_surf, hx + 190, hy + 140, 24, g_pal.tile);
        fill_round_rect(&g_surf, hx + 92, hy + 138, 112, 30, 15, g_pal.tile);
        hui_draw_text_px(&g_surf, hx + 24, hy + 200, "No network", 16, g_pal.sidefg);
        hui_draw_text_px(&g_surf, hx + 24, hy + 228, "Connect to update forecast",
                         12, g_pal.sidemuted);
        hui_fill_rect(&g_surf, hx + 24, hy + 256, SIDE_W - 48, 1, g_pal.sideborder);
        hui_draw_text_px(&g_surf, hx + 24, hy + 272, "Today      -- C", 16, g_pal.sidefg);
        hui_draw_text_px(&g_surf, hx + 24, hy + 302, "Tomorrow   -- C", 16, g_pal.sidefg);
        hui_draw_text_px(&g_surf, hx + 24, hy + 332,
                         "Hourly data unavailable offline", 12, g_pal.sidemuted);
        int bw = 132, bx = hx + 24, by = hy + 366;
        fill_round_rect(&g_surf, bx, by, bw, 30, 15, g_pal.tile);
        hui_draw_text_center_px(&g_surf, bx, by + 8, bw, "Change", 12, g_pal.tileglyph);
        hui_draw_text_px(&g_surf, hx + 24, hy + 424, "Desktop weather widget",
                         12, g_pal.sidemuted);
        hui_draw_text_px(&g_surf, hx + 24, hy + 442, "Network service offline",
                         12, g_pal.sidemuted);
    }
}

/* S2c：hpdesk hs_launcher_render 同源外观（500x350、搜索框、6 列 x 3 行）。 */
static void draw_launcher_label(int cx, int cy, int w, const char *name, uint32_t col)
{
    char b[32];
    int n = 0;
    while (name && name[n] && n < 31) { b[n] = name[n]; n++; }
    b[n] = 0;
    while (n > 1 && hui_text_width(b, 11) > w - 6) b[--n] = 0;
    hui_draw_text_center_px(&g_surf, cx, cy, w, b, 11, col);
}

static void draw_app_launcher(void)
{
    if (!g_launcher_open) return;
    int x, y, list_y, pad, cw, ch;
    launcher_geom(&x, &y, &list_y, &pad, &cw, &ch);
    draw_card(x, y, LAUNCH_W, LAUNCH_H, 16, g_pal.window, g_pal.border, 1);

    /* 搜索框（hpdesk: x+16,y+16,w-32,h40,r8；边框 accent）。 */
    draw_card(x + 16, y + 16, LAUNCH_W - 32, 40, 8, g_pal.side, g_pal.accent, 0);
    fill_circle(&g_surf, x + 31, y + 33, 7, g_pal.accent);
    fill_circle(&g_surf, x + 31, y + 33, 5, g_pal.side);
    for (int k = 0; k < 7; k++)
        hui_fill_rect(&g_surf, x + 36 + k, y + 38 + k, 2, 2, g_pal.accent);

    if (g_launcher_query[0]) {
        hui_draw_text_px(&g_surf, x + 50, y + 25, g_launcher_query, 18, g_pal.text);
        int tw = hui_text_width(g_launcher_query, 18);
        hui_fill_rect(&g_surf, x + 50 + tw + 2, y + 25, 2, 20, g_pal.accent);
    } else {
        hui_draw_text_px(&g_surf, x + 50, y + 28, "Type to search apps", 14,
                         g_pal.muted);
        hui_fill_rect(&g_surf, x + 50, y + 25, 2, 20, g_pal.accent);
    }

    int match[MAX_APPS_TOTAL];
    int nm = launcher_filter(match);
    if (nm <= 0) {
        hui_draw_text_center_px(&g_surf, x + pad, list_y + 105,
                                LAUNCH_W - 2 * pad, "No matching apps", 16,
                                g_pal.muted);
        return;
    }
    if (g_launcher_sel < 0 || g_launcher_sel >= nm) g_launcher_sel = 0;
    int rows = (nm + LAUNCH_COLS - 1) / LAUNCH_COLS;
    int sel_row = g_launcher_sel / LAUNCH_COLS;
    if (sel_row < g_launcher_scroll) g_launcher_scroll = sel_row;
    if (sel_row >= g_launcher_scroll + LAUNCH_ROWS)
        g_launcher_scroll = sel_row - LAUNCH_ROWS + 1;
    int maxs = rows - LAUNCH_ROWS;
    if (maxs < 0) maxs = 0;
    if (g_launcher_scroll > maxs) g_launcher_scroll = maxs;
    if (g_launcher_scroll < 0) g_launcher_scroll = 0;

    for (int r = 0; r < LAUNCH_ROWS; r++) {
        int row = g_launcher_scroll + r;
        if (row >= rows) break;
        for (int c = 0; c < LAUNCH_COLS; c++) {
            int pos = row * LAUNCH_COLS + c;
            if (pos >= nm) break;
            int gi = match[pos];
            int cx = x + pad + c * cw;
            int cy = list_y + r * ch;
            int sel = (pos == g_launcher_sel);
            if (sel) {
                draw_card(cx + 2, cy + 2, cw - 4, ch - 4, 10, g_pal.tilehot,
                          g_pal.accent, 0);
            }
            int isz = 44, ix = cx + (cw - isz) / 2, iy = cy + 10;
            fill_round_rect(&g_surf, ix, iy, isz, isz, 10, g_pal.tile);
            hui_icon_bmp(&g_surf, ix + 6, iy + 6, 32, g_pal.tileglyph,
                         app_icon_bits(gi));
            draw_launcher_label(cx, cy + ch - 26, cw, app_name_at(gi),
                                g_pal.text);
        }
    }

    if (rows > LAUNCH_ROWS) {
        int tx = x + LAUNCH_W - 14, ty = list_y + 6;
        int th = LAUNCH_ROWS * ch - 12;
        int thumb_h = th * LAUNCH_ROWS / rows;
        if (thumb_h < 24) thumb_h = 24;
        int thumb_y = ty + (th - thumb_h) * g_launcher_scroll / maxs;
        fill_round_rect(&g_surf, tx, ty, 4, th, 2, g_pal.btn);
        fill_round_rect(&g_surf, tx, thumb_y, 4, thumb_h, 2,
                        hp_accent());
    }
}

static void draw_weather_card(void)
{
    int x = (int)g_fw - 166, y = (int)g_fh - 126, w = 152, h = 106;
    int hot = in_rect(g_cursor_x, g_cursor_y, x, y, w, h);
    draw_card(x, y, w, h, 14, g_pal.side, g_pal.sideborder, 1);
    hui_draw_text_px(&g_surf, x + 14, y + 10, "Weather", 12, hp_accent());
    hui_draw_text_px(&g_surf, x + 14, y + 26, "No network", 16, g_pal.sidefg);
    hui_draw_text_px(&g_surf, x + 14, y + 48, "Offline - tap card", 12, g_pal.sidemuted);
    int bw = 84, bh = 22;
    fill_round_rect(&g_surf, x + 14, y + 72, bw, bh, 11,
                    hot ? g_pal.tilehot : g_pal.tile);
    hui_draw_text_center_px(&g_surf, x + 14, y + 76, bw, "Change", 12, g_pal.tileglyph);
}

static void blit_window(shell_win_t *w)
{
    if (!w->px || w->minimized) return;
    uint32_t *dst = g_surf.px;
    const uint32_t *src = w->px;
    int sx = w->x, sy = w->y + HDESK_TITLE_H;
    int fast = (w->w == w->surf_w && w->h == w->surf_h);
    int top_clip = topbar_inset();
    for (int yy = 0; yy < w->h; yy++) {
        int dy = sy + yy;
        if (dy < top_clip || dy >= (int)g_fh) continue;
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

static void draw_title_button(int cx, int cy, int kind, int hot, uint32_t base)
{
    uint32_t bg = base;
    uint32_t fg = g_pal.text;
    if (kind == 0 && hot) { bg = g_pal.err; fg = 0x00FFFFFFu; }
    else if (hot) bg = g_pal.btnhot;
    fill_circle(&g_surf, cx, cy, 9, bg);
    if (kind == 0) {
        hui_draw_text_center_px(&g_surf, cx - 10, cy - 6, 20, "X", 12, fg);
    } else if (kind == 1) {
        int s = 4;
        hui_fill_rect(&g_surf, cx - s, cy - s, 2 * s + 1, 2, fg);
        hui_fill_rect(&g_surf, cx - s, cy + s - 1, 2 * s + 1, 2, fg);
        hui_fill_rect(&g_surf, cx - s, cy - s, 2, 2 * s + 1, fg);
        hui_fill_rect(&g_surf, cx + s - 1, cy - s, 2, 2 * s + 1, fg);
    } else {
        hui_fill_rect(&g_surf, cx - 4, cy, 9, 2, fg);
    }
}

static void draw_one_window(shell_win_t *w, int focused)
{
    if (w->minimized) return;
    int ox = w->x, oy = w->y;
    int ow = w->w, oh = w->h + HDESK_TITLE_H;
    fill_round_rect_blend(&g_surf, ox + 5, oy + 8, ow, oh, 12, 0x000000,
                          focused ? 55 : 32);
    fill_round_rect(&g_surf, ox - 2, oy - 2, ow + 4, oh + 4, 12,
                    focused ? g_pal.border : g_pal.sideborder);
    fill_round_rect(&g_surf, ox, oy, ow, oh, 10, g_pal.window);
    uint32_t title = focused ? g_pal.title : g_pal.titleunf;
    fill_round_rect(&g_surf, ox, oy, ow, HDESK_TITLE_H + 12, 10, title);
    hui_fill_rect(&g_surf, ox, oy + HDESK_TITLE_H - 1, ow, 11, title);
    hui_fill_rect(&g_surf, ox + 1, oy + HDESK_TITLE_H - 1, ow - 2, 1,
                  focused ? g_pal.accent : g_pal.sideborder);
    {
        const char *title = w->title[0] ? w->title : "APP";
        const uint32_t *wico = hs_ico_menu;
        if (!strcmp(title, "TERMINAL")) wico = hs_ico_menu_bar;
        else if (!strcmp(title, "FILES")) wico = hs_ico_home_v2;
        else if (!strcmp(title, "TASKS")) wico = hs_ico_clock;
        else if (!strcmp(title, "SETTINGS")) wico = hs_ico_settings;
        else if (!strcmp(title, "NOTES")) wico = hs_ico_doc_list;
        else if (!strcmp(title, "CALCULATOR")) wico = hs_ico_add;
        else if (!strcmp(title, "BROWSER")) wico = hs_ico_search;
        uint32_t tc = focused ? g_pal.text : g_pal.muted;
        hui_icon_bmp(&g_surf, ox + 4, oy + 3, 18, tc, wico);
        hui_draw_text_px(&g_surf, ox + 26, oy + 6, title, 12, tc);
    }

    int rgt = ox + ow;
    int by = oy + 14;
    int hotx = g_cursor_x, hoty = g_cursor_y;
    draw_title_button(rgt - 16, by, 0,
        hotx >= rgt - 26 && hotx < rgt - 6 && hoty >= by - 10 && hoty < by + 10,
        g_pal.window);
    draw_title_button(rgt - 40, by, 1,
        hotx >= rgt - 50 && hotx < rgt - 30 && hoty >= by - 10 && hoty < by + 10,
        g_pal.window);
    draw_title_button(rgt - 64, by, 2,
        hotx >= rgt - 74 && hotx < rgt - 54 && hoty >= by - 10 && hoty < by + 10,
        g_pal.window);

    blit_window(w);
}

static void draw_taskbar(void)
{
    if (g_nwin <= 0) return;
    int sx, sy, sw, sh, cw;
    taskbar_metrics(&sx, &sy, &sw, &sh, &cw);
    draw_card(sx, sy, sw, sh, 16, g_pal.side, g_pal.sideborder, 1);
    for (int i = 0; i < g_nwin; i++) {
        int bx = sx + 8 + i * (cw + 4), by = sy + 4, bh = sh - 8;
        int focused = (i == top_visible_win());
        int hot = in_rect(g_cursor_x, g_cursor_y, bx, by, cw, bh);
        uint32_t fill;
        uint32_t fg;
        if (focused) { fill = g_pal.tile; fg = g_pal.tileglyph; }
        else { fill = hot ? g_pal.btnhot : g_pal.btn; fg = g_wins[i].minimized ? g_pal.muted : g_pal.sidefg; }
        fill_round_rect(&g_surf, bx, by, cw, bh, 11, fill);
        char t[18];
        int k = 0;
        const char *src = g_wins[i].title[0] ? g_wins[i].title : "APP";
        for (; src[k] && k < 14; k++) t[k] = src[k];
        t[k] = 0;
        while (k > 1 && hui_text_width(t, 12) > cw - 12) t[--k] = 0;
        hui_draw_text_px(&g_surf, bx + 7, by + 6, t, 12, fg);
    }
}

static int runapp_wrap_lines(char lines[4][128], int maxw)
{
    const char *p = g_ext_err;
    int n = 0;
    while (*p && n < 4) {
        int len = 0;
        lines[n][0] = 0;
        while (*p) {
            char probe[128];
            if (len >= (int)sizeof(lines[n]) - 2) break;
            for (int i = 0; i < len; i++) probe[i] = lines[n][i];
            probe[len] = *p;
            probe[len + 1] = 0;
            if (hui_text_width(probe, 12) > maxw) break;
            lines[n][len++] = *p++;
            lines[n][len] = 0;
        }
        if (*p && len > 0) {
            int cut = -1;
            for (int i = len - 1; i > 0; i--) {
                if (lines[n][i] == ' ') { cut = i; break; }
            }
            if (cut > 0) {
                p -= (len - cut);
                lines[n][cut] = 0;
                while (*p == ' ') p++;
                len = cut;
            }
        }
        if (len <= 0) break;
        n++;
    }
    return n;
}

static void draw_runapp_dialog(void)
{
    if (!g_ext_err[0]) return;
    int dx, dy, dw, dh;
    runapp_dialog_geom(&dx, &dy, &dw, &dh);
    /* 模态遮罩，避免背景内容干扰阅读。 */
    fill_round_rect_blend(&g_surf, 0, 0, (int)g_fw, (int)g_fh, 0, 0x000000, 92);
    draw_card(dx, dy, dw, dh, 16, g_pal.window, g_pal.border, 1);

    /* 错误标记 + 标题 */
    fill_circle(&g_surf, dx + 34, dy + 35, 13, g_pal.err);
    hui_draw_text_px(&g_surf, dx + 31, dy + 26, "!", 18, 0x00FFFFFFu);
    hui_draw_text_px(&g_surf, dx + 58, dy + 25, "LAUNCH FAILED", 16, g_pal.err);
    hui_fill_rect(&g_surf, dx + 24, dy + 62, dw - 48, 1, g_pal.border);

    /* 错误正文自动换行（最多 4 行） */
    char lines[4][128];
    int nl = runapp_wrap_lines(lines, dw - 56);
    for (int i = 0; i < nl; i++)
        hui_draw_text_px(&g_surf, dx + 28, dy + 78 + i * 21, lines[i], 12, g_pal.text);

    /* OK 按钮 + 键盘提示 */
    int bx = dx + dw - 28 - ERR_OK_W;
    int by = dy + dh - 26 - ERR_OK_H;
    int hot = in_rect(g_cursor_x, g_cursor_y, bx, by, ERR_OK_W, ERR_OK_H);
    fill_round_rect(&g_surf, bx, by, ERR_OK_W, ERR_OK_H, 10,
                    hot ? g_pal.tilehot : g_pal.tile);
    int tw = hui_text_width("OK", 14);
    hui_draw_text_px(&g_surf, bx + (ERR_OK_W - tw) / 2, by + 11, "OK", 14, g_pal.tileglyph);
    hui_draw_text_px(&g_surf, dx + 28, by + 12, "ENTER / ESC", 11, g_pal.muted);
}

/* hpdesk 同源 Xcursor 箭头（/usr/share/cursors/default.xcur）；
 * 解析失败时退回旧的十字准星，保证桌面始终有指针。 */
static struct {
    uint32_t px[48 * 48];
    int w, h, hx, hy, ready;
} g_xcur;

static uint32_t xcur_rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void cursor_load_xcursor(void)
{
    static uint8_t buf[32 * 1024];
    int fd = open("/usr/share/cursors/default.xcur", 0);
    if (fd < 0) return;
    int n = (int)read(fd, buf, sizeof(buf));
    close(fd);
    if (n < 16 || !(buf[0] == 'X' && buf[1] == 'c' && buf[2] == 'u' && buf[3] == 'r'))
        return;
    uint32_t ntoc = xcur_rd32(buf + 12);
    if (ntoc == 0 || ntoc > 256 || 16u + ntoc * 12u > (uint32_t)n) return;
    uint32_t want = 24, best_d = 0xFFFFFFFFu, best_pos = 0, best_nom = 0;
    for (uint32_t i = 0; i < ntoc; i++) {
        const uint8_t *t = buf + 16 + i * 12;
        uint32_t type = xcur_rd32(t), sub = xcur_rd32(t + 4), pos = xcur_rd32(t + 8);
        if (type != 0xFFFD0002u || pos + 36u > (uint32_t)n) continue;
        uint32_t d = sub > want ? sub - want : want - sub;
        if (d < best_d) { best_d = d; best_pos = pos; best_nom = sub; }
    }
    if (!best_nom) return;
    const uint8_t *c = buf + best_pos;
    uint32_t w = xcur_rd32(c + 16), h = xcur_rd32(c + 20);
    uint32_t xh = xcur_rd32(c + 24), yh = xcur_rd32(c + 28);
    if (xcur_rd32(c) != 36u || w == 0 || h == 0 || w > 48 || h > 48) return;
    if (best_pos + 36u + w * h * 4u > (uint32_t)n) return;
    const uint8_t *p = c + 36;
    for (uint32_t j = 0; j < h; j++)
        for (uint32_t i = 0; i < w; i++)
            g_xcur.px[j * w + i] = xcur_rd32(p + 4u * (j * w + i));
    g_xcur.w = (int)w; g_xcur.h = (int)h;
    g_xcur.hx = xh < w ? (int)xh : (int)(w / 2);
    g_xcur.hy = yh < h ? (int)yh : (int)(h / 2);
    g_xcur.ready = 1;
    printf("[DESK-SHELL] cursor=xcur %dx%d hot=(%d,%d)\n",
           g_xcur.w, g_xcur.h, g_xcur.hx, g_xcur.hy);
}

static void draw_cursor(void)
{
    if (g_cursor_x <= 0 && g_cursor_y <= 0) return;
    if (g_cursor_x < 0 || g_cursor_y < 0) return;
    if (g_xcur.ready) {
        int ox = g_cursor_x - g_xcur.hx, oy = g_cursor_y - g_xcur.hy;
        for (int j = 0; j < g_xcur.h; j++) {
            int y = oy + j;
            if (y < 0 || y >= g_surf.h) continue;
            for (int i = 0; i < g_xcur.w; i++) {
                int x = ox + i;
                if (x < 0 || x >= g_surf.w) continue;
                uint32_t p = g_xcur.px[j * g_xcur.w + i];
                int a = (int)(p >> 24);
                if (!a) continue;
                uint32_t *d = &g_surf.px[y * g_surf.stride + x];
                *d = a >= 255 ? (p & 0xFFFFFFu) : blend_rgb(*d, p & 0xFFFFFFu, a);
            }
        }
        return;
    }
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

static void draw_bottom_indicator(void)
{
    if (g_nwin > 0) return;
    /* hpdesk 默认 Dock/工作区指示：居中 124x6 金色胶囊。 */
    int w = 124, h = 6, x = ((int)g_fw - w) / 2, y = (int)g_fh - 10;
    fill_round_rect(&g_surf, x, y, w, h, 3, hp_accent());
}

static void draw_frame(void)
{
    int theme = read_theme();
    load_pal(theme);
    draw_wallpaper(theme);
    draw_desktop_clock();
    draw_weather_card();
    int top = top_visible_win();
    for (int i = 0; i < g_nwin; i++)
        draw_one_window(&g_wins[i], i == top);
    draw_taskbar();
    draw_bottom_indicator();
    draw_topbar();
    draw_sidebar();
    if (g_launcher_open) draw_app_launcher();
    draw_runapp_dialog();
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
    int font_ok = hui_font_init() == 0;
    printf("[DESK-SHELL] font=%s path=/fonts/DejaVuSans-Subset.ttf\n",
           font_ok ? "TTF" : "BITMAP5x7");
    cursor_load_xcursor();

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
    g_sidebar_open = read_sidebar_open();
    g_side_scroll = 0;
    if (g_sidebar_open) printf("[DESK-SHELL] sidebar restored open (persist=1)\n");
    ensure_wallpaper_schema();
    update_clock();
    int ticks = 0;
    /* Keep g_loop_ticks valid during the first frame (banner/armed state). */
    g_loop_ticks = 0;
    draw_frame();
    printf("[UDESK] scene submitted to LFB\n");

    while (!g_quit) {
        g_loop_ticks = ticks;
        process_messages();
        handle_input();
        if (ticks > 0 && (ticks % 100) == 0) {
            reload_ext_apps();
            if (update_clock()) g_redraw = 1;
        }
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