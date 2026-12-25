/* ============================================================================
 * HepuOS K2.2 — files_gui：ring3 文件管理器窗口
 * 通过 SYS_READDIR 枚举目录；点击目录进入，ROOT/DATA/BIN 快捷跳转。
 * ========================================================================== */
#include "ulib.h"
#include "hepu/desk.h"

#define WIN_W 720
#define WIN_H 460
#define MAX_ENT 14

typedef struct { const char *label; const char *path; } nav_t;
static const nav_t g_nav[3] = {
    {"ROOT", "/"}, {"DATA", "/data"}, {"BIN", "/bin"}
};

static char g_path[160] = "/";
static char g_names[MAX_ENT][64];
static char g_types[MAX_ENT];
static int g_count;
static int g_status;
static int g_total;
static char g_err[80];
static int g_need_draw;

static int streq(const char *a, const char *b) { return strcmp(a, b) == 0; }

static void path_up(char *p)
{
    int n = (int)strlen(p);
    if (n <= 1) { strcpy(p, "/"); return; }
    while (n > 1 && p[n - 1] == '/') n--;
    while (n > 1 && p[n - 1] != '/') n--;
    if (n > 1) n--;
    p[n] = 0;
    if (p[0] == 0) strcpy(p, "/");
}

static void path_join(char *out, int cap, const char *base, const char *name)
{
    if (streq(name, "..")) {
        strncpy(out, base, (size_t)cap - 1);
        out[cap - 1] = 0;
        path_up(out);
        return;
    }
    int pos = 0;
    int bl = (int)strlen(base);
    for (int i = 0; i < bl && pos < cap - 1; i++) out[pos++] = base[i];
    if (pos == 0 || out[pos - 1] != '/') {
        if (pos < cap - 1) out[pos++] = '/';
    }
    for (int i = 0; name[i] && pos < cap - 1; i++) out[pos++] = name[i];
    out[pos] = 0;
}

static void load_dir(const char *path)
{
    static char buf[4096];
    g_count = 0;
    g_status = 0;
    g_err[0] = 0;
    int n = (int)syscall3(SYS_READDIR, (uint64_t)(uintptr_t)path,
                          (uint64_t)(uintptr_t)buf, sizeof(buf));
    if (n < 0) {
        strcpy(g_err, "READDIR FAILED");
        g_status = 1;
        return;
    }
    g_total = 0;
    int off = 0;
    while (off + 2 < n) {
        const char *name = buf + off;
        int nl = 0;
        while (off + nl < n && name[nl]) nl++;
        if (off + nl + 1 >= n) break;
        char t = buf[off + nl + 1];
        off += nl + 3; /* name\0 type\0 \0：SYS_READDIR 每项固定 name+3 字节 */
        if (nl == 0 || streq(name, ".")) continue;
        g_total++;
        if (g_count < MAX_ENT) {
            int k = 0;
            for (; k < nl && k < 63; k++) g_names[g_count][k] = name[k];
            g_names[g_count][k] = 0;
            g_types[g_count] = t;
            g_count++;
        }
    }
}

static void draw_button(hdesk_t *d, int x, int y, int w, int h, const char *label)
{
    hdesk_fill_rect(d, x, y, w, h, HUI_COLOR_BTN);
    hdesk_draw_frame(d, x, y, w, h, 2, HUI_COLOR_BORDER);
    hui_draw_text_center(&d->surf, x, y + (h - 14) / 2, w, label, 2, HUI_COLOR_TEXT);
}

static void draw_ui(hdesk_t *d)
{
    hdesk_fill_rect(d, 0, 0, WIN_W, WIN_H, HUI_COLOR_WINDOW);
    hdesk_fill_rect(d, 0, 0, WIN_W, 34, HUI_COLOR_TOPBAR);
    hdesk_draw_text(d, 12, 10, "FILES  USERSPACE FILE MANAGER", 2, HUI_COLOR_TEXT);

    for (int i = 0; i < 3; i++) draw_button(d, 10 + i * 92, 40, 86, 28, g_nav[i].label);
    draw_button(d, WIN_W - 104, 40, 94, 28, "REFRESH");

    hdesk_fill_rect(d, 10, 74, WIN_W - 20, 28, 0x00141C28);
    hdesk_draw_frame(d, 10, 74, WIN_W - 20, 28, 2, HUI_COLOR_BORDER);
    hdesk_draw_text(d, 18, 81, g_path, 2, HUI_COLOR_ACCENT);

    int y0 = 110;
    if (g_status) {
        hdesk_draw_text(d, 20, y0 + 20, g_err, 2, HUI_COLOR_ERR);
    } else {
        for (int i = 0; i < g_count; i++) {
            int y = y0 + i * 22;
            int isdir = (g_types[i] == 'd');
            hdesk_fill_rect(d, 12, y, WIN_W - 24, 20,
                            (i & 1) ? 0x0026303C : 0x00202A36);
            hdesk_draw_text(d, 20, y + 3, isdir ? "[D]" : "[F]", 1,
                            isdir ? HUI_COLOR_ACCENT : HUI_COLOR_MUTED);
            hdesk_draw_text(d, 62, y + 2, g_names[i], 1, HUI_COLOR_TEXT);
        }
        if (g_count == 0)
            hdesk_draw_text(d, 20, y0 + 12, "(EMPTY DIRECTORY)", 2, HUI_COLOR_MUTED);
    }

    char info[96];
    int pos = 0;
    const char *pre = "ENTRIES ";
    for (; *pre && pos < 90; pre++) info[pos++] = *pre;
    itoa(g_total, info + pos, 10);
    while (info[pos]) pos++;
    const char *post = "  — CLICK A DIRECTORY TO OPEN, ESC EXIT";
    for (; *post && pos < 95; post++) info[pos++] = *post;
    info[pos] = 0;
    hdesk_draw_text(d, 14, WIN_H - 22, info, 1, HUI_COLOR_MUTED);
}

static int handle_click(const char *name, char type)
{
    if (type != 'd' && !streq(name, "..")) return 0;
    char np[160];
    path_join(np, sizeof(np), g_path, name);
    strcpy(g_path, np);
    strcpy(g_err, "LOADING");
    g_status = 1;
    printf("[FILES-GUI] cd %s\n", g_path);
    return 1;
}

int main(void)
{
    printf("[FILES-GUI] start pid=%d\n", getpid());
    hdesk_t d;
    if (hdesk_connect(&d, WIN_W, WIN_H, "FILES") != 0) {
        printf("[FILES-GUI] FAIL connect\n");
        return 1;
    }
    load_dir(g_path);
    draw_ui(&d);
    hdesk_commit(&d);
    printf("[FILES-GUI] READY pid=%d count=%d\n", getpid(), g_count);

    int quit = 0, ticks = 0, prev_buttons = 0;
    while (!quit) {
        int kind, code, x, y, buttons;
        while (hdesk_poll_event(&d, &kind, &code, &x, &y, &buttons)) {
            if (kind == HDESK_EV_KEY) {
                if (code == 27) quit = 1;
                else if (code == 'r' || code == 'R') {
                    load_dir(g_path);
                    g_need_draw = 1;
                }
            } else if (kind == HDESK_EV_MOUSE) {
                int pressed = (buttons & 1) && !(prev_buttons & 1);
                prev_buttons = buttons;
                if (!pressed) continue;
                int changed = 0;
                if (hdesk_hit(x, y, WIN_W - 104, 40, 94, 28)) {
                    load_dir(g_path);
                    changed = 1;
                } else {
                    for (int i = 0; i < 3; i++) {
                        if (hdesk_hit(x, y, 10 + i * 92, 40, 86, 28)) {
                            strcpy(g_path, g_nav[i].path);
                            load_dir(g_path);
                            changed = 1;
                            break;
                        }
                    }
                }
                if (!changed && x >= 12 && x < WIN_W - 12 && y >= 110) {
                    int row = (y - 110) / 22;
                    if (row >= 0 && row < g_count) {
                        changed = handle_click(g_names[row], g_types[row]);
                        if (changed) load_dir(g_path);
                    }
                }
                if (changed) g_need_draw = 1;
            }
        }
        if (g_need_draw) {
            draw_ui(&d);
            hdesk_commit(&d);
            g_need_draw = 0;
        }
        ticks++;
        if (ticks > 20 && g_status && g_err[0] && streq(g_err, "LOADING")) {
            load_dir(g_path);
            g_need_draw = 1;
            g_status = 0;
        }
        syscall1(SYS_SLEEP, 10);
    }
    hdesk_close(&d);
    printf("[FILES-GUI] EXIT ticks=%d\n", ticks);
    return 0;
}

void _start(void)
{
    exit(main());
}