#ifndef UDESK_WM_H
#define UDESK_WM_H

#include <stdint.h>

/* 用户态桌面窗口/合成核心。
 *
 * 这一层只认矩形和文本，不碰帧缓冲地址，也不认 32/64 位的 syscall；
 * udesk32.c 提供 udesk_wm_fill_rect()/udesk_wm_draw_text() 两个宿主函数。
 * 目的不是再画一张静态演示图，而是把“窗口列表、焦点、拖拽、关闭、dock
 * 恢复、合成顺序”先做成可复用的用户态层，后续 hpdesk 的窗口内容才能往上接。
 */

#define UDW_MAX_WINDOWS 6

typedef struct {
    int  id;
    int  visible;
    int  x, y, w, h;
    char title[32];
} udw_window_t;

typedef struct {
    int screen_w, screen_h;
    int count;
    udw_window_t win[UDW_MAX_WINDOWS];
    int focus;              /* 数组下标，-1 = 没有焦点 */
    int dragging;
    int drag_idx;
    int drag_dx, drag_dy;
    int mouse_x, mouse_y;
    int last_buttons;
} udw_wm_t;

/* 绘制后端由宿主 udesk32.c 提供；这里只声明，不放函数指针表。 */
void udesk_wm_fill_rect(int x, int y, int w, int h, uint32_t rgb);
void udesk_wm_draw_text(int x, int y, const char *s, int scale, uint32_t rgb);

#define UDW_EV_KEY    1
#define UDW_EV_MOUSE  2

#define UDW_ACTION_NONE 0
#define UDW_ACTION_EXIT 1

void udw_init(udw_wm_t *wm, int screen_w, int screen_h);
void udw_draw(udw_wm_t *wm);
int  udw_event(udw_wm_t *wm, int type, int x, int y, uint32_t buttons, uint32_t key);

#endif /* UDESK_WM_H */
