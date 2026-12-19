/* ============================================================================
 * HepuOS K0/K1 — 用户态最小合成器 desk_compositor（64 位）
 *
 * 职责:
 *   - 独占 SYS_FB_ACQUIRE 的前台 framebuffer（唯一 owner），任何 app 不碰 LFB；
 *   - 创建 IPC 邮箱并发布 /desk.pid；接收 app 的 CONNECT/COMMIT/CLOSE；
 *   - 用 SYS_SHM_CREATE/SYS_SHM_ATTACH 创建共享窗口表面；app 在共享表面绘制；
 *   - compositor 每帧把共享表面 blit 到 framebuffer，再 SYS_FB_FLIP；
 *   - 独占 SYS_INPUT_POLL，把键鼠事件经 IPC 转发给当前窗口（本地坐标）；
 *   - ESC / 标题栏关闭按钮 / app 主动 CLOSE 都能退出；退出释放 FB 与共享段。
 *
 * 启动方式（测试/回退入口）:
 *   kernel cmdline 设 hepu.desk=udesk，镜像里 /bin/udesk64.elf 指向本程序；
 *   本程序从 /desk_app 读取要拉起的 GUI app 路径（缺省 calculator_gui.elf）。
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

typedef struct {
    int active;
    int win_id;
    int app_pid;
    int w, h;
    int x, y;
    int shm_id;
    uint32_t *px;
    char title[48];
    int frames;
} comp_win_t;

static volatile uint32_t *g_fb;
static uint32_t g_fw, g_fh, g_fstride;
static hui_surf_t g_surf;
static comp_win_t g_win;
static int g_cursor_x = -1, g_cursor_y = -1;
static uint32_t g_prev_buttons;
static int g_redraw;
static int g_quit;
static hdesk_ipc_msg_t g_rx __attribute__((aligned(4096)));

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

static void read_app_path(char *out, int cap)
{
    const char *def = "/bin/calculator_gui.elf";
    strncpy(out, def, (size_t)cap - 1);
    out[cap - 1] = 0;
    int fd = open(HDESK_PATH_APP, 0);
    if (fd < 0) return;
    char buf[160];
    int n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n <= 0) return;
    buf[n] = 0;
    int i = 0;
    while (i < n && (buf[i] == ' ' || buf[i] == '\t' || buf[i] == '\r' || buf[i] == '\n')) i++;
    int j = i;
    while (j < n && buf[j] != '\r' && buf[j] != '\n' && buf[j] != ' ' && buf[j] != '\t') j++;
    if (j > i && buf[i] == '/' && (j - i) < cap) {
        memcpy(out, buf + i, (size_t)(j - i));
        out[j - i] = 0;
    }
}

static int spawn_app(const char *path)
{
    int pid = fork();
    if (pid < 0) {
        printf("[COMPOSITOR] FAIL fork\n");
        return -1;
    }
    if (pid == 0) {
        char *argv[2];
        char *envp[1];
        argv[0] = (char *)path;
        argv[1] = 0;
        envp[0] = 0;
        execve(path, argv, envp);
        printf("[COMPOSITOR] FAIL execve %s\n", path);
        exit(127);
    }
    printf("[COMPOSITOR] spawn launcher_pid=%d target=%s\n", pid, path);
    return pid;
}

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

static void send_event_to_app(int kind, int code, int x, int y, int buttons)
{
    if (!g_win.active || g_win.app_pid <= 0) return;
    hdesk_wire_t w;
    memset(&w, 0, sizeof(w));
    w.type = HDESK_MSG_EVENT;
    w.win_id = (uint32_t)g_win.win_id;
    w.a = kind;
    w.b = code;
    w.c = x;
    w.d = y;
    w.e = buttons;
    /* 事件可丢弃但尽量发：队列满时重试 4 次，不阻塞合成主循环太久 */
    for (int i = 0; i < 4; i++) {
        int rc = (int)syscall4(SYS_IPC_SEND, (uint64_t)g_win.app_pid,
                               (uint64_t)HDESK_MSG_EVENT,
                               (uint64_t)(uintptr_t)&w, sizeof(w));
        if (rc == 0) return;
    }
}

static void draw_cursor(void)
{
    if (g_cursor_x < 0 || g_cursor_y < 0) return;
    int x = g_cursor_x, y = g_cursor_y;
    /* 12x12 白框 + 内部黑十字，和 udesk 的可见性策略一致 */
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

static void draw_background(void)
{
    hui_fill_rect(&g_surf, 0, 0, (int)g_fw, (int)g_fh, HUI_COLOR_BG);
    hui_fill_rect(&g_surf, 0, 0, (int)g_fw, 40, HUI_COLOR_TOPBAR);
    hui_draw_text(&g_surf, 16, 12, "HEPUOS K0 USER COMPOSITOR", 2, HUI_COLOR_TEXT);
    hui_draw_text(&g_surf, (int)g_fw - 156, 14, "64BIT RING3", 2, HUI_COLOR_MUTED);

    /* 背景信息卡：每条都是 K0 协议的真实边界，便于截图/串口对照 */
    hui_fill_rect(&g_surf, 36, 72, 396, 150, 0x00182638u);
    hui_draw_frame(&g_surf, 36, 72, 396, 150, 2, HUI_COLOR_BORDER);
    hui_draw_text(&g_surf, 52, 88, "COMPOSITOR OWNS FRAMEBUFFER", 2, HUI_COLOR_TEXT);
    hui_draw_text(&g_surf, 52, 116, "APP RENDERS IN SHARED SURFACE", 2, HUI_COLOR_TEXT);
    hui_draw_text(&g_surf, 52, 144, "IPC CONNECT / COMMIT / EVENT", 2, HUI_COLOR_MUTED);
    hui_draw_text(&g_surf, 52, 172, "SHM SEGMENT: SYS_SHM_CREATE", 2, HUI_COLOR_MUTED);
    hui_draw_text(&g_surf, 52, 198, "ESC OR TITLE CLOSE TO EXIT", 1, HUI_COLOR_ACCENT);

    hui_fill_rect(&g_surf, 0, (int)g_fh - 30, (int)g_fw, 30, HUI_COLOR_TOPBAR);
    char line[128];
    int pos = 0;
    append_str(line, &pos, sizeof(line), "COMPOSITOR PID ");
    append_int(line, &pos, sizeof(line), getpid());
    append_str(line, &pos, sizeof(line), "  WINDOW ");
    append_int(line, &pos, sizeof(line), g_win.active ? g_win.win_id : 0);
    append_str(line, &pos, sizeof(line), "  FRAMES ");
    append_int(line, &pos, sizeof(line), g_win.frames);
    hui_draw_text(&g_surf, 16, (int)g_fh - 20, line, 2, HUI_COLOR_TEXT);
}

static void draw_window(void)
{
    if (!g_win.active) {
        hui_draw_text(&g_surf, (int)g_fw / 2 - 150, (int)g_fh / 2 - 8,
                      "WAITING FOR APP CONNECT...", 2, HUI_COLOR_MUTED);
        return;
    }
    int ox = g_win.x, oy = g_win.y;
    int ow = g_win.w, oh = g_win.h + HDESK_TITLE_H;
    hui_fill_rect(&g_surf, ox + 6, oy + 8, ow, oh, 0x00080C14u);
    hui_fill_rect(&g_surf, ox, oy, ow, oh, HUI_COLOR_WINDOW);
    hui_fill_rect(&g_surf, ox, oy, ow, HDESK_TITLE_H, HUI_COLOR_TITLE);
    hui_draw_frame(&g_surf, ox, oy, ow, oh, 2, HUI_COLOR_BORDER);
    hui_draw_text(&g_surf, ox + 10, oy + 8, g_win.title[0] ? g_win.title : "APP",
                  2, HUI_COLOR_TEXT);
    /* 关闭按钮 [X] */
    int bx = ox + ow - 26, by = oy + 4;
    hui_fill_rect(&g_surf, bx, by, 20, 20, HUI_COLOR_ERR);
    hui_draw_text(&g_surf, bx + 4, by + 3, "X", 2, HUI_COLOR_TEXT);

    if (g_win.px) {
        uint32_t *dst = g_surf.px;
        const uint32_t *src = g_win.px;
        int sx = g_win.x, sy = g_win.y + HDESK_TITLE_H;
        for (int yy = 0; yy < g_win.h; yy++) {
            int dy = sy + yy;
            if (dy < 0 || dy >= (int)g_fh) continue;
            uint32_t *drow = dst + (uint32_t)dy * (uint32_t)g_surf.stride;
            const uint32_t *srow = src + (uint32_t)yy * (uint32_t)g_win.w;
            for (int xx = 0; xx < g_win.w; xx++) {
                int dx = sx + xx;
                if (dx < 0 || dx >= (int)g_fw) continue;
                drow[dx] = srow[xx];
            }
        }
    }
}

static void draw_frame(void)
{
    draw_background();
    draw_window();
    draw_cursor();
    syscall0(SYS_FB_FLIP);
    g_redraw = 0;
}

static void handle_connect(int sender, const hdesk_wire_t *req)
{
    if (g_win.active) {
        printf("[COMPOSITOR] reject CONNECT from pid=%d (window busy)\n", sender);
        return;
    }
    int w = (int)req->width, h = (int)req->height;
    if (w < 80) w = 80;
    if (h < 60) h = 60;
    if (w > 800) w = 800;
    if (h > 600) h = 600;
    uint64_t bytes = (uint64_t)w * (uint64_t)h * 4ULL;
    if (bytes > 512ULL * 4096ULL) {
        printf("[COMPOSITOR] reject CONNECT size too large %dx%d\n", w, h);
        return;
    }
    int shm_id = (int)syscall1(SYS_SHM_CREATE, bytes);
    if (shm_id <= 0) {
        printf("[COMPOSITOR] FAIL shm_create bytes=%d\n", (int)bytes);
        return;
    }
    uint64_t va = syscall1(SYS_SHM_ATTACH, (uint64_t)shm_id);
    if ((int64_t)va <= 0 || va > 0x00007FFFFFFFFFFFULL) {
        printf("[COMPOSITOR] FAIL shm_attach id=%d\n", shm_id);
        return;
    }
    memset(&g_win, 0, sizeof(g_win));
    g_win.active = 1;
    g_win.win_id = 1;
    g_win.app_pid = sender;
    g_win.w = w;
    g_win.h = h;
    g_win.shm_id = shm_id;
    g_win.px = (uint32_t *)(uintptr_t)va;
    /* 靠右放置：左侧留给协议说明卡，窗口不遮挡说明文字。 */
    g_win.x = (int)g_fw - w - 60;
    g_win.y = ((int)g_fh - (h + HDESK_TITLE_H)) / 2;
    if (g_win.x < 20) g_win.x = 20;
    if (g_win.y < 50) g_win.y = 50;
    strncpy(g_win.title, req->title, sizeof(g_win.title) - 1);
    g_win.title[sizeof(g_win.title) - 1] = 0;

    hdesk_wire_t welcome;
    memset(&welcome, 0, sizeof(welcome));
    welcome.type = HDESK_MSG_WELCOME;
    welcome.win_id = (uint32_t)g_win.win_id;
    welcome.width = (uint32_t)w;
    welcome.height = (uint32_t)h;
    welcome.stride = (uint32_t)w;
    welcome.shm_id = (uint32_t)shm_id;
    if (send_wire(sender, &welcome) != 0)
        printf("[COMPOSITOR] FAIL send WELCOME pid=%d\n", sender);
    printf("[COMPOSITOR] CONNECT app_pid=%d win=%d shm=%d size=%dx%d\n",
           sender, g_win.win_id, shm_id, w, h);
    g_redraw = 1;
}

static void process_messages(void)
{
    for (int i = 0; i < 16; i++) {
        int rc = (int)syscall1(SYS_IPC_RECV, (uint64_t)(uintptr_t)&g_rx);
        if (rc != 1) break;
        if (g_rx.length < sizeof(hdesk_wire_t)) continue;
        hdesk_wire_t w;
        memcpy(&w, g_rx.data, sizeof(w));
        if (w.type == HDESK_MSG_CONNECT && g_rx.type == HDESK_MSG_CONNECT) {
            handle_connect((int)g_rx.sender_pid, &w);
        } else if (w.type == HDESK_MSG_COMMIT && g_win.active &&
                   (int)g_rx.sender_pid == g_win.app_pid) {
            g_win.frames++;
            if (g_win.frames == 1)
                printf("[COMPOSITOR] COMMIT first frame app_pid=%d win=%d\n",
                       g_win.app_pid, g_win.win_id);
            g_redraw = 1;
        } else if (w.type == HDESK_MSG_CLOSE && g_win.active &&
                   (int)g_rx.sender_pid == g_win.app_pid) {
            printf("[COMPOSITOR] CLOSE app_pid=%d frames=%d\n",
                   g_win.app_pid, g_win.frames);
            g_quit = 1;
        }
    }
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
            if (ev.code == 27) {
                printf("[COMPOSITOR] ESC received\n");
                if (g_win.active) {
                    send_event_to_app(HDESK_EV_KEY, 27, 0, 0, (int)ev.buttons);
                }
                g_quit = 1;
                g_redraw = 1;
                return;
            }
            if (g_win.active)
                send_event_to_app(HDESK_EV_KEY, (int)ev.code, 0, 0, (int)ev.buttons);
            g_redraw = 1;
        } else if (ev.type == INPUT_UAPI_MOUSE) {
            g_cursor_x = ev.x;
            g_cursor_y = ev.y;
            int clicked = (ev.buttons & 1u) && !(g_prev_buttons & 1u);
            g_prev_buttons = ev.buttons;
            if (g_win.active) {
                int lx = ev.x - g_win.x;
                int ly = ev.y - (g_win.y + HDESK_TITLE_H);
                send_event_to_app(HDESK_EV_MOUSE, 0, lx, ly, (int)ev.buttons);
                /* 标题栏关闭按钮命中：合成器直接发 ESC，让 app 走正常 CLOSE 路径 */
                if (clicked) {
                    int bx = g_win.x + g_win.w - 26;
                    int by = g_win.y + 4;
                    if (ev.x >= bx && ev.x < bx + 20 && ev.y >= by && ev.y < by + 20) {
                        printf("[COMPOSITOR] title close clicked\n");
                        send_event_to_app(HDESK_EV_KEY, 27, 0, 0, (int)ev.buttons);
                    }
                }
            }
            g_redraw = 1;
        }
    }
}

int main(void)
{
    printf("[COMPOSITOR] start pid=%d\n", getpid());
    if ((int)syscall0(SYS_IPC_QUEUE_CREATE) < 0) {
        printf("[COMPOSITOR] FAIL ipc queue create\n");
        return 1;
    }
    publish_pid();

    char app_path[160];
    read_app_path(app_path, (int)sizeof(app_path));
    int launcher_pid = spawn_app(app_path);

    hepu_fb_desc_t desc;
    if ((int64_t)syscall1(SYS_FB_DESC, (uint64_t)(uintptr_t)&desc) < 0) {
        printf("[COMPOSITOR] FAIL fb_desc\n");
        return 1;
    }
    int acquire_32 = (desc.flags & HEPU_FB_FLAG_DOUBLE_BUFFERED) &&
                     (desc.flags & HEPU_FB_FLAG_ACQUIRE_32BPP);
    if (!desc.phys || !desc.width || !desc.height ||
        !(acquire_32 || (desc.bpp == 32 && desc.pitch >= desc.width * 4))) {
        printf("[COMPOSITOR] FAIL fb_desc contract\n");
        return 1;
    }
    g_fw = desc.width;
    g_fh = desc.height;
    g_fstride = acquire_32 ? desc.width : desc.pitch / 4;
    uint64_t fbv = syscall1(SYS_FB_ACQUIRE, 0);
    if (!fbv || fbv == (uint64_t)-16) {
        printf("[COMPOSITOR] FAIL fb_acquire rc=%x\n", (unsigned int)(uint32_t)fbv);
        return 1;
    }
    g_fb = (volatile uint32_t *)(uintptr_t)fbv;
    g_surf.px = (uint32_t *)(uintptr_t)fbv;
    g_surf.w = (int)g_fw;
    g_surf.h = (int)g_fh;
    g_surf.stride = (int)g_fstride;
    g_cursor_x = (int)g_fw / 2;
    g_cursor_y = (int)g_fh / 2;
    printf("[COMPOSITOR] fb_acquired %dx%d stride=%d launcher_pid=%d\n",
           (int)g_fw, (int)g_fh, (int)g_fstride, launcher_pid);

    g_redraw = 1;
    int ticks = 0;
    while (!g_quit) {
        process_messages();
        handle_input();
        if (g_redraw) draw_frame();
        ticks++;
        if (ticks == 10)
            printf("[COMPOSITOR] main loop alive, input active, waiting app\n");
        msleep(10);
    }

    if (g_win.active) {
        send_event_to_app(HDESK_EV_KEY, 27, 0, 0, 0);
        msleep(50);
    }
    syscall0(SYS_FB_RELEASE);
    syscall1(SYS_UNLINK, (uint64_t)(uintptr_t)HDESK_PATH_PID);
    syscall1(SYS_UNLINK, (uint64_t)(uintptr_t)HDESK_PATH_PID_DATA);
    printf("[COMPOSITOR] exit ticks=%d frames=%d\n", ticks, g_win.frames);
    return 0;
}

void _start(void)
{
    exit(main());
}