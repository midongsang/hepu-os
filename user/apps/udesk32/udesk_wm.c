/* 用户态窗口/合成核心；32/64 共用，不依赖任何内核头。 */
#include "udesk_wm.h"

#define C_BG       0x00101828u
#define C_BG2      0x00142030u
#define C_TOPBAR   0x00283858u
#define C_ACCENT   0x004080C0u
#define C_WINDOW   0x00303848u
#define C_TITLE    0x00504838u
#define C_TITLE_F  0x00604C38u
#define C_BORDER   0x00A08868u
#define C_BORDER_F 0x00D0A870u
#define C_TEXT     0x00E8E8F0u
#define C_MUTED    0x0090A0B0u
#define C_CLOSE    0x00B05050u
#define C_DOCK     0x00202834u
#define C_DOCK_ON  0x00406878u
#define C_SHADOW   0x00080C12u

static void scopy(char *d, const char *s, int max)
{
    int i = 0;
    if (!d || max <= 0) return;
    while (s && s[i] && i < max - 1) { d[i] = s[i]; i++; }
    d[i] = 0;
}

static int inside(int x, int y, int rx, int ry, int rw, int rh)
{
    return x >= rx && y >= ry && x < rx + rw && y < ry + rh;
}

static int min_i(int a, int b) { return a < b ? a : b; }
static int max_i(int a, int b) { return a > b ? a : b; }

static int find_id(udw_wm_t *wm, int id)
{
    for (int i = 0; i < wm->count; i++)
        if (wm->win[i].id == id) return i;
    return -1;
}

static void raise_window(udw_wm_t *wm, int idx)
{
    if (idx < 0 || idx >= wm->count) return;
    if (idx == wm->count - 1) { wm->focus = idx; return; }
    udw_window_t tmp = wm->win[idx];
    for (int i = idx; i < wm->count - 1; i++) wm->win[i] = wm->win[i + 1];
    wm->win[wm->count - 1] = tmp;
    wm->focus = wm->count - 1;
}

static int add_window(udw_wm_t *wm, int id, const char *title,
                      int x, int y, int w, int h)
{
    if (wm->count >= UDW_MAX_WINDOWS) return -1;
    udw_window_t *win = &wm->win[wm->count];
    win->id = id;
    win->visible = 1;
    win->x = x; win->y = y; win->w = w; win->h = h;
    scopy(win->title, title, (int)sizeof(win->title));
    wm->focus = wm->count;
    wm->count++;
    return 0;
}

void udw_init(udw_wm_t *wm, int screen_w, int screen_h)
{
    if (!wm) return;
    wm->screen_w = screen_w;
    wm->screen_h = screen_h;
    wm->count = 0;
    wm->focus = -1;
    wm->dragging = 0;
    wm->drag_idx = -1;
    wm->drag_dx = wm->drag_dy = 0;
    wm->mouse_x = screen_w / 2;
    wm->mouse_y = screen_h / 2;
    wm->last_buttons = 0;

    int cx = screen_w / 2;
    int cy = screen_h / 2;
    add_window(wm, 0, "HEPU WINDOW MANAGER", cx - 430, cy - 230, 560, 330);
    add_window(wm, 1, "SYSTEM", cx - 60, cy - 70, 440, 250);
}

static void draw_close_box(int x, int y, int hot)
{
    udesk_wm_fill_rect(x, y, 18, 18, hot ? C_CLOSE : 0x00603838u);
    for (int i = 0; i < 10; i++) {
        udesk_wm_fill_rect(x + 4 + i, y + 4 + i, 2, 2, C_TEXT);
        udesk_wm_fill_rect(x + 4 + 9 - i, y + 4 + i, 2, 2, C_TEXT);
    }
}

static void draw_one(udw_wm_t *wm, int i)
{
    udw_window_t *w = &wm->win[i];
    int focused = (i == wm->focus);
    if (!w->visible) return;

    udesk_wm_fill_rect(w->x + 10, w->y + 10, w->w, w->h, C_SHADOW);
    udesk_wm_fill_rect(w->x, w->y, w->w, w->h, C_WINDOW);

    udesk_wm_fill_rect(w->x, w->y, w->w, 34, focused ? C_TITLE_F : C_TITLE);
    udesk_wm_fill_rect(w->x, w->y + 34, w->w, 2,
                 focused ? C_BORDER_F : C_BORDER);
    udesk_wm_fill_rect(w->x, w->y, 2, w->h,
                 focused ? C_BORDER_F : C_BORDER);
    udesk_wm_fill_rect(w->x + w->w - 2, w->y, 2, w->h,
                 focused ? C_BORDER_F : C_BORDER);
    udesk_wm_fill_rect(w->x, w->y + w->h - 2, w->w, 2,
                 focused ? C_BORDER_F : C_BORDER);

    udesk_wm_draw_text(w->x + 14, w->y + 10, w->title, 2, C_TEXT);
    draw_close_box(w->x + w->w - 28, w->y + 8,
                   inside(wm->mouse_x, wm->mouse_y,
                          w->x + w->w - 28, w->y + 8, 18, 18));

    if (w->id == 0) {
        udesk_wm_draw_text(w->x + 24, w->y + 72, "RING 3 WINDOW COMPOSITOR", 2, C_TEXT);
        udesk_wm_draw_text(w->x + 24, w->y + 112, "WINDOW LIST AND Z ORDER", 2, C_MUTED);
        udesk_wm_draw_text(w->x + 24, w->y + 152, "FOCUS DRAG CLOSE", 2, C_MUTED);
        udesk_wm_draw_text(w->x + 24, w->y + 206, "DRAG TITLE BAR TO MOVE", 2, C_ACCENT);
        udesk_wm_draw_text(w->x + 24, w->y + 246, "CLICK DOCK TO RESTORE", 2, C_ACCENT);
    } else {
        udesk_wm_draw_text(w->x + 24, w->y + 70, "USER PROCESS", 2, C_TEXT);
        udesk_wm_draw_text(w->x + 24, w->y + 108, "FB OWNER HELD", 2, C_MUTED);
        udesk_wm_draw_text(w->x + 24, w->y + 146, "INPUT POLL ACTIVE", 2, C_MUTED);
        udesk_wm_draw_text(w->x + 24, w->y + 194, "SECOND WINDOW", 2, C_ACCENT);
    }
}

static void draw_dock(udw_wm_t *wm)
{
    int dock_w = 300;
    int x = wm->screen_w / 2 - dock_w / 2;
    int y = wm->screen_h - 64;
    udesk_wm_fill_rect(x, y, dock_w, 38, C_DOCK);
    udesk_wm_fill_rect(x, y, dock_w, 2, C_BORDER);

    int ids[2] = {0, 1};
    const char *labels[2] = {"WM", "SYS"};
    for (int i = 0; i < 2; i++) {
        int bx = x + 16 + i * 140;
        int hot = inside(wm->mouse_x, wm->mouse_y, bx, y + 6, 120, 26);
        int active = (wm->focus >= 0 && wm->win[wm->focus].id == ids[i]);
        udesk_wm_fill_rect(bx, y + 6, 120, 26,
                     hot ? C_DOCK_ON : (active ? 0x00304858u : 0x00243040u));
        udesk_wm_draw_text(bx + 14, y + 13, labels[i], 2,
                     active ? C_TEXT : C_MUTED);
    }
}

void udw_draw(udw_wm_t *wm)
{
    if (!wm) return;
    int w = wm->screen_w, h = wm->screen_h;

    udesk_wm_fill_rect(0, 0, w, h, C_BG);
    udesk_wm_fill_rect(0, h / 2, w, h - h / 2, C_BG2);

    udesk_wm_fill_rect(0, 0, w, 38, C_TOPBAR);
    udesk_wm_fill_rect(0, 38, w, 2, C_ACCENT);
    udesk_wm_draw_text(18, 12, "HEPU USER DESKTOP", 2, C_TEXT);
    udesk_wm_draw_text(w - 160, 12, "WINDOW LAYER", 2, C_ACCENT);

    for (int i = 0; i < wm->count; i++) draw_one(wm, i);
    draw_dock(wm);
}

static int hit_window(udw_wm_t *wm, int x, int y)
{
    for (int i = wm->count - 1; i >= 0; i--) {
        udw_window_t *w = &wm->win[i];
        if (w->visible && inside(x, y, w->x, w->y, w->w, w->h)) return i;
    }
    return -1;
}

static int hit_dock(udw_wm_t *wm, int x, int y)
{
    int dock_w = 300;
    int dx = wm->screen_w / 2 - dock_w / 2;
    int dy = wm->screen_h - 64;
    if (!inside(x, y, dx, dy, dock_w, 38)) return -1;
    int ids[2] = {0, 1};
    for (int i = 0; i < 2; i++) {
        int bx = dx + 16 + i * 140;
        if (inside(x, y, bx, dy + 6, 120, 26)) return ids[i];
    }
    return -1;
}

int udw_event(udw_wm_t *wm, int type, int x, int y, uint32_t buttons, uint32_t key)
{
    if (!wm) return UDW_ACTION_NONE;

    if (type == UDW_EV_KEY) {
        if (key == 27) return UDW_ACTION_EXIT;   /* ESC：退出用户桌面 */
        if (key == 9 && wm->count > 0) {         /* TAB：循环焦点 */
            wm->focus = (wm->focus + 1) % wm->count;
            raise_window(wm, wm->focus);
        }
        return UDW_ACTION_NONE;
    }
    if (type != UDW_EV_MOUSE) return UDW_ACTION_NONE;

    wm->mouse_x = x;
    wm->mouse_y = y;

    int down = (buttons & 1u) && !(wm->last_buttons & 1u);
    int up = !(buttons & 1u) && (wm->last_buttons & 1u);
    wm->last_buttons = (int)buttons;

    if (wm->dragging && (buttons & 1u)) {
        if (wm->drag_idx < 0 || wm->drag_idx >= wm->count) {
            wm->dragging = 0; wm->drag_idx = -1; return UDW_ACTION_NONE;
        }
        udw_window_t *w = &wm->win[wm->drag_idx];
        w->x = x - wm->drag_dx;
        w->y = y - wm->drag_dy;
        w->x = max_i(4, min_i(w->x, wm->screen_w - w->w - 4));
        w->y = max_i(42, min_i(w->y, wm->screen_h - w->h - 4));
        return UDW_ACTION_NONE;
    }
    if (up) {
        wm->dragging = 0;
        wm->drag_idx = -1;
        return UDW_ACTION_NONE;
    }
    if (!down) return UDW_ACTION_NONE;

    /* 先看 close 按钮，再看标题栏/窗口体 */
    int idx = hit_window(wm, x, y);
    if (idx >= 0) {
        udw_window_t *w = &wm->win[idx];
        int close_hot = inside(x, y, w->x + w->w - 28, w->y + 8, 18, 18);
        raise_window(wm, idx);
        idx = wm->focus;
        w = &wm->win[idx];
        if (close_hot) {
            w->visible = 0;
            wm->dragging = 0;
            wm->drag_idx = -1;
            for (int i = wm->count - 1; i >= 0; i--) {
                if (wm->win[i].visible) { wm->focus = i; break; }
            }
            if (wm->focus < 0) wm->focus = -1;
            return UDW_ACTION_NONE;
        }
        if (inside(x, y, w->x, w->y, w->w, 34)) {
            wm->dragging = 1;
            wm->drag_idx = idx;
            wm->drag_dx = x - w->x;
            wm->drag_dy = y - w->y;
        }
        return UDW_ACTION_NONE;
    }

    int dock_id = hit_dock(wm, x, y);
    if (dock_id >= 0) {
        int di = find_id(wm, dock_id);
        if (di >= 0) {
            wm->win[di].visible = 1;
            raise_window(wm, di);
        }
    }
    return UDW_ACTION_NONE;
}
