/* ============================================================================
 * HepuOS K2.2 — terminal_gui：ring3 桌面里的终端窗口
 * fork /bin/shell.elf，通过两根 pipe 接 stdin/stdout；窗口只走 hdesk 协议。
 * ========================================================================== */
#include "ulib.h"
#include "hepu/desk.h"

#define WIN_W 760
#define WIN_H 460
#define ROWS  14
#define COLS  78

static char g_lines[ROWS][COLS + 1];
static int g_nlines;
static int g_curlen;
static int g_in_fd = -1;
static int g_out_fd = -1;
static int g_child = -1;
static int g_shell_done;
static int g_need_draw;
static int g_ticks;

static void clear_lines(void)
{
    memset(g_lines, 0, sizeof(g_lines));
    g_nlines = 1;
    g_curlen = 0;
}

static void newline(void)
{
    if (g_nlines < ROWS) g_nlines++;
    else {
        for (int i = 0; i < ROWS - 1; i++)
            memcpy(g_lines[i], g_lines[i + 1], COLS + 1);
        memset(g_lines[ROWS - 1], 0, COLS + 1);
    }
    g_curlen = 0;
}

static void put_char(char c)
{
    if (c == '\r') return;
    if (c == '\n') { newline(); return; }
    if (c == '\b' || c == 0x7F) {
        if (g_curlen > 0) {
            g_curlen--;
            g_lines[g_nlines - 1][g_curlen] = 0;
        }
        return;
    }
    if (c == '\t') {
        for (int k = 0; k < 4; k++) put_char(' ');
        return;
    }
    if (c < 32 || c > 126) return;
    if (g_curlen >= COLS) newline();
    g_lines[g_nlines - 1][g_curlen++] = c;
    g_lines[g_nlines - 1][g_curlen] = 0;
}

static void drain_output(void)
{
    if (g_out_fd < 0) return;
    char buf[128];
    for (int i = 0; i < 8; i++) {
        int n = read(g_out_fd, buf, sizeof(buf));
        if (n <= 0) break;
        for (int k = 0; k < n; k++) put_char(buf[k]);
        g_need_draw = 1;
    }
}

static void spawn_shell(void)
{
    int in[2], out[2];
    memset(in, 0, sizeof(in));
    memset(out, 0, sizeof(out));
    if ((int)syscall1(SYS_PIPE, (uint64_t)(uintptr_t)in) != 0 ||
        (int)syscall1(SYS_PIPE, (uint64_t)(uintptr_t)out) != 0) {
        put_char('!'); put_char(' '); put_char('p'); put_char('i'); put_char('p'); put_char('e');
        return;
    }
    int pid = fork();
    if (pid < 0) {
        close(in[0]); close(in[1]); close(out[0]); close(out[1]);
        return;
    }
    if (pid == 0) {
        close(in[1]); close(out[0]);
        (void)syscall2(SYS_DUP2, (uint64_t)in[0], 0);
        (void)syscall2(SYS_DUP2, (uint64_t)out[1], 1);
        (void)syscall2(SYS_DUP2, (uint64_t)out[1], 2);
        if (in[0] > 2) close(in[0]);
        if (out[1] > 2) close(out[1]);
        char *argv[2];
        char *envp[1];
        argv[0] = (char *)"/bin/shell.elf";
        argv[1] = 0;
        envp[0] = 0;
        execve("/bin/shell.elf", argv, envp);
        exit(127);
    }
    close(in[0]);
    close(out[1]);
    g_in_fd = in[1];
    g_out_fd = out[0];
    g_child = pid;
    (void)syscall3(SYS_FCNTL, (uint64_t)g_out_fd, 4, 0x800);
    put_char('['); put_char('s'); put_char('h'); put_char('e'); put_char('l'); put_char('l');
    put_char(' '); put_char('p'); put_char('i'); put_char('d'); put_char(' ');
    char nb[12]; itoa(pid, nb, 10);
    for (int i = 0; nb[i]; i++) put_char(nb[i]);
    put_char(']'); put_char('\n');
}

static void draw_ui(hdesk_t *d)
{
    hdesk_fill_rect(d, 0, 0, WIN_W, WIN_H, HUI_COLOR_WINDOW);
    hdesk_fill_rect(d, 8, 8, WIN_W - 16, WIN_H - 46, HUI_COLOR_INPUT);
    hdesk_draw_frame(d, 8, 8, WIN_W - 16, WIN_H - 46, 2, HUI_COLOR_BORDER);

    /* 终端用 hpdesk 同源 UI TTF 的等宽步进排版（14px / cell 9px）：
     * 78 列 * 9 = 702px，留出左右各 16px 后仍在内框 736px 内。 */
    for (int i = 0; i < g_nlines && i < ROWS; i++) {
        hui_draw_text_mono_px(&d->surf, 16, 16 + i * 22, g_lines[i],
                              14, 9, HUI_COLOR_TEXT);
    }
    if (g_shell_done) {
        hdesk_draw_text(d, 16, WIN_H - 32, "SHELL EXITED - CLOSE TITLE BAR TO LEAVE", 1,
                        HUI_COLOR_ERR);
    } else {
        hdesk_draw_text(d, 16, WIN_H - 32,
                        "TYPE COMMANDS: help / ls / cat / pwd / echo / date / uname / exit",
                        1, HUI_COLOR_MUTED);
    }
}

static void send_input(const char *s, int n)
{
    if (g_in_fd < 0 || g_shell_done) return;
    write(g_in_fd, s, (size_t)n);
}

static int handle_key(int code, int *quit)
{
    if (code == 27) { *quit = 1; return 1; }
    if (code == '\r' || code == '\n') {
        char c = '\n'; send_input(&c, 1); return 1;
    }
    if (code == 8 || code == 127) {
        char c = 0x7F; send_input(&c, 1); return 1;
    }
    if (code >= 32 && code <= 126) {
        char c = (char)code; send_input(&c, 1); return 1;
    }
    return 0;
}

int main(void)
{
    printf("[TERM-GUI] start pid=%d\n", getpid());
    hdesk_t d;
    if (hdesk_connect(&d, WIN_W, WIN_H, "TERMINAL") != 0) {
        printf("[TERM-GUI] FAIL connect\n");
        return 1;
    }
    /* hpdesk 终端同源 OpenMonoNerd ASCII 子集（18KB），等宽步进不串列。 */
    (void)hui_font_init_path("/fonts/OpenMonoNerd-ASCII.ttf");
    hui_theme_load();
    clear_lines();
    spawn_shell();
    draw_ui(&d);
    hdesk_commit(&d);
    printf("[TERM-GUI] READY pid=%d win=%d\n", getpid(), d.win_id);

    int quit = 0;
    int prev_buttons = 0;
    while (!quit) {
        drain_output();
        int kind, code, x, y, buttons;
        while (hdesk_poll_event(&d, &kind, &code, &x, &y, &buttons)) {
            if (kind == HDESK_EV_KEY) {
                handle_key(code, &quit);
            } else if (kind == HDESK_EV_MOUSE) {
                prev_buttons = buttons;
                (void)prev_buttons;
            }
        }
        if (g_child > 0) {
            int st = 0;
            int wr = waitpid(g_child, &st, 1);
            if (wr == g_child) {
                g_child = -1;
                g_shell_done = 1;
                put_char('\n');
                const char *msg = "[shell process exited]";
                for (int i = 0; msg[i]; i++) put_char(msg[i]);
                g_need_draw = 1;
            }
        }
        if ((g_ticks % 32) == 0 && hui_theme_poll()) g_need_draw = 1;
        if (g_need_draw) {
            draw_ui(&d);
            hdesk_commit(&d);
            g_need_draw = 0;
        }
        g_ticks++;
        syscall1(SYS_SLEEP, 10);
    }
    if (g_in_fd >= 0) close(g_in_fd);
    if (g_out_fd >= 0) close(g_out_fd);
    hdesk_close(&d);
    printf("[TERM-GUI] EXIT ticks=%d\n", g_ticks);
    return 0;
}

void _start(void)
{
    exit(main());
}