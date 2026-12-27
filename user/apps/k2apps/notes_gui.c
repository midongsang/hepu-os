/* ============================================================================
 * HepuOS K2.2 — notes_gui：ring3 桌面便签/文本编辑器窗口
 * 键盘直接编辑；保存到 /data/notes.txt（ESC 保存并退出，SAVE 按钮只保存）。
 * ========================================================================== */
#include "ulib.h"
#include "hepu/desk.h"

#define INIT_W 720
#define INIT_H 460
static int g_win_w = INIT_W;
static int g_win_h = INIT_H;
#define MAX_TEXT 2000
#define WRAP 40
#define SHOW_LINES 13
#define O_WRONLY 1
#define O_CREAT  0x40

static char g_text[MAX_TEXT + 1];
static int g_len;
static int g_need_draw;
static int g_ticks;
static int g_last_save = -10000;
static char g_lines[80][WRAP + 1];
static int g_nlines;

static void load_notes(void)
{
    g_len = 0;
    g_text[0] = 0;
    int fd = open("/data/notes.txt", 0);
    if (fd < 0) return;
    int n = read(fd, g_text, MAX_TEXT);
    close(fd);
    if (n > 0) {
        g_len = n;
        g_text[g_len] = 0;
    }
}

static void save_notes(void)
{
    syscall1(SYS_UNLINK, (uint64_t)(uintptr_t)"/data/notes.txt");
    int fd = open("/data/notes.txt", O_WRONLY | O_CREAT);
    if (fd >= 0) {
        if (g_len > 0) write(fd, g_text, (size_t)g_len);
        close(fd);
        g_last_save = g_ticks;
        printf("[NOTES-GUI] saved %d bytes\n", g_len);
    }
}

static void wrap_text(void)
{
    g_nlines = 0;
    int i = 0;
    while (i <= g_len) {
        if (g_nlines >= 80) break;
        int col = 0;
        while (i < g_len && g_text[i] != '\n') {
            unsigned char c = (unsigned char)g_text[i];
            int step = 1;
            if (c >= 0xC0) {
                if ((c & 0xE0) == 0xC0) step = 2;
                else if ((c & 0xF0) == 0xE0) step = 3;
                else if ((c & 0xF8) == 0xF0) step = 4;
                for (int k = 1; k < step; k++) {
                    if (i + k >= g_len ||
                        ((unsigned char)g_text[i + k] & 0xC0) != 0x80) {
                        step = k;
                        break;
                    }
                }
            }
            if (col + step >= WRAP) break;
            for (int k = 0; k < step; k++) g_lines[g_nlines][col + k] = g_text[i + k];
            col += step;
            g_lines[g_nlines][col] = 0;
            /* S2b-3: 比例 TTF 按真实像素宽度换行（编辑区宽 g_win_w-16，左右留白 18+18）。 */
            if (col > step && hui_text_width_raw(g_lines[g_nlines], 16) > g_win_w - 52) {
                col -= step;
                g_lines[g_nlines][col] = 0;
                break;
            }
            i += step;
        }
        g_lines[g_nlines][col] = 0;
        g_nlines++;
        if (i < g_len && g_text[i] == '\n') i++;
        else if (col == 0 && i >= g_len) break;
    }
    if (g_nlines == 0) g_nlines = 1;
}

static void draw_ui(hdesk_t *d)
{
    hdesk_fill_rect(d, 0, 0, g_win_w, g_win_h, HUI_COLOR_WINDOW);
    hdesk_fill_rect(d, g_win_w - 100, 8, 86, 26, HUI_COLOR_BTN);
    hdesk_draw_frame(d, g_win_w - 100, 8, 86, 26, 2, HUI_COLOR_BORDER);
    hui_draw_text_center_px(&d->surf, g_win_w - 100, 8 + (26 - 16) / 2, 86, "SAVE", 16,
                            HUI_COLOR_TEXT);

    hdesk_fill_rect(d, 8, 40, g_win_w - 16, g_win_h - 80, HUI_COLOR_INPUT);
    hdesk_draw_frame(d, 8, 40, g_win_w - 16, g_win_h - 80, 2, HUI_COLOR_BORDER);

    wrap_text();
    int show_lines = (g_win_h - 84) / 24;
    if (show_lines < 1) show_lines = 1;
    if (show_lines > 80) show_lines = 80;
    int start = g_nlines > show_lines ? g_nlines - show_lines : 0;
    int row = 0;
    int caret_lx = 18, caret_ly = 50;
    for (int i = start; i < g_nlines && row < show_lines; i++, row++) {
        hui_draw_text_px_raw(&d->surf, 18, 50 + row * 24, g_lines[i], 16, HUI_COLOR_TEXT);
        if (i == g_nlines - 1) {
            int cx = 18 + hui_text_width_raw(g_lines[i], 16);
            hdesk_fill_rect(d, cx, 50 + row * 24 + 1, 2, 17, HUI_COLOR_ACCENT);
            caret_lx = cx; caret_ly = 50 + row * 24 + 1;
        }
    }
    /* S3b-5: 上报文本光标供合成器输入法候选条跟随。 */
    hdesk_set_text_caret(d, 1, caret_lx, caret_ly, 17);

    char foot[160];
    int p = 0;
    const char *a = hui_tr("CHARS ");
    for (; *a; a++) foot[p++] = *a;
    itoa(g_len, foot + p, 10); while (foot[p]) p++;
    const char *b = g_win_w < 640
        ? hui_tr("  ENTER=NL  BKSP=DEL  ESC=SAVE+EXIT")
        : hui_tr("  TYPE TO EDIT  ENTER=NEWLINE  BKSP=DELETE  ESC=SAVE+EXIT");
    for (; *b && p < 150; b++) foot[p++] = *b;
    if (g_ticks - g_last_save < 200) {
        const char *s = hui_tr("  SAVED");
        for (int k = 0; s[k] && p < 154; k++) foot[p++] = s[k];
    }
    foot[p] = 0;
    hui_draw_text_px_raw(&d->surf, 14, g_win_h - 28, foot, 12, HUI_COLOR_MUTED);
}

/* S3b-5: IME 提交的 UTF-8 文本追加到便签末尾。 */
static void insert_utf8(const char *text)
{
    if (!text) return;
    for (int i = 0; text[i] && g_len < MAX_TEXT; i++) {
        g_text[g_len++] = text[i];
    }
    g_text[g_len] = 0;
    g_need_draw = 1;
}

static void key_edit(int code)
{
    if (code == '\r' || code == '\n') {
        if (g_len < MAX_TEXT) { g_text[g_len++] = '\n'; g_text[g_len] = 0; }
        g_need_draw = 1; return;
    }
    if (code == 8 || code == 127) {
        if (g_len > 0) {
            int j = g_len - 1;
            while (j > 0 && ((unsigned char)g_text[j] & 0xC0) == 0x80) j--;
            g_len = j;
            g_text[g_len] = 0;
        }
        g_need_draw = 1; return;
    }
    if (code >= 32 && code <= 126) {
        if (g_len < MAX_TEXT) { g_text[g_len++] = (char)code; g_text[g_len] = 0; }
        g_need_draw = 1;
    }
}

int main(void)
{
    printf("[NOTES-GUI] start pid=%d\n", getpid());
    hdesk_t d;
    if (hdesk_connect(&d, g_win_w, g_win_h, "NOTES") != 0) {
        printf("[NOTES-GUI] FAIL connect\n");
        return 1;
    }
    /* S3c-2c: 高倍率/小窗口下连接时桌面可能已钳制初始表面，先同步逻辑尺寸再首绘。 */
    g_win_w = d.surf.w;
    g_win_h = d.surf.h;
    hdesk_set_resizable(&d, 1);
    hui_theme_load();
    load_notes();
    draw_ui(&d);
    hdesk_commit(&d);
    printf("[NOTES-GUI] READY pid=%d chars=%d\n", getpid(), g_len);

    int quit = 0, prev_buttons = 0;
    while (!quit) {
        g_ticks++;
        int kind, code, x, y, buttons;
        char text[48];
        while (hdesk_poll_event_ex(&d, &kind, &code, &x, &y, &buttons,
                                   text, (int)sizeof(text))) {
            if (kind == HDESK_EV_TEXT) {
                insert_utf8(text);
                printf("[NOTES-GUI] ime text bytes=%d total=%d\n", (int)strlen(text), g_len);
            } else if (kind == HDESK_EV_RESIZE) {
                g_win_w = d.surf.w;
                g_win_h = d.surf.h;
                printf("[NOTES-GUI] resize %dx%d reflow\n", g_win_w, g_win_h);
                g_need_draw = 1;
            } else if (kind == HDESK_EV_KEY) {
                if (code == 27) {
                    save_notes();
                    quit = 1;
                } else if (code == 0xA4) { /* P1-1: F5 (宿主 Ctrl+S 合成键) 保存 */
                    save_notes();
                    printf("[NOTES-GUI] F5 save total=%d\n", g_len);
                    g_need_draw = 1;
                } else {
                    key_edit(code);
                }
            } else if (kind == HDESK_EV_MOUSE) {
                int pressed = (buttons & 1) && !(prev_buttons & 1);
                prev_buttons = buttons;
                if (pressed && hdesk_hit(x, y, g_win_w - 100, 8, 86, 26)) {
                    save_notes();
                    g_need_draw = 1;
                }
            }
        }
        if ((g_ticks % 32) == 0 && hui_theme_poll()) g_need_draw = 1;
        if (g_need_draw) {
            draw_ui(&d);
            hdesk_commit(&d);
            g_need_draw = 0;
        }
        syscall1(SYS_SLEEP, 10);
    }
    hdesk_close(&d);
    printf("[NOTES-GUI] EXIT ticks=%d\n", g_ticks);
    return 0;
}

void _start(void)
{
    exit(main());
}