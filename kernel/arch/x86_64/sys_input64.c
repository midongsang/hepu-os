/* 64 位输入事件 syscall（P3：ring3 用户桌面输入闭环）
 *
 * 32 位版本见 kernel/arch/x86/sys_input.c。64 位不重造设备层，只把
 * keyboard64/USB 键盘缓冲与鼠标状态归一成同一个 20 字节事件。
 * 桌面 owner 存在时，64 位桌面主循环会跳过键盘消费（见 hsinput.c），
 * 因此这里的 keyboard64/USB 键盘读取不会被内核桌面抢走。
 *
 * P2-2 / OPEN-DESK-WHEEL-01：鼠标事件 code 字段携带 signed 滚轮增量
 * （正=上滚/远离用户，负=下滚；每格通常为 ±1），布局仍固定 20 字节。
 * 即使 x/y/buttons 未变，只要累计 wheel 非 0 也会上报一条鼠标事件。
 */

#include <stdint.h>
#include <stddef.h>
#include "input_uapi.h"
#include "display_backend.h"

extern int copy_to_user(void *user_dst, const void *kernel_src, size_t size);
extern int user_process_get_current_pid(void);

extern void usb64_poll(void);
extern int  usb64_kbd_available(void);
extern int  usb64_kbd_haschar(void);
extern int  usb64_kbd_getchar(void);
extern int  usb64_mouse_available(void);
extern void usb64_mouse_get(int *x, int *y, int *left, int *right);
extern int  usb64_tablet_available(void);
extern void usb64_tablet_get(int *x, int *y, int *left, int *right);
extern int  xhci64_present(void);
extern int  xhci64_mouse_available(void);
extern void xhci64_mouse_get(int *x, int *y, int *left, int *right);

extern int  keyboard64_haschar(void);
extern int  keyboard64_getchar(void);
extern void keyboard64_poll(void);
extern void mouse64_update(int screen_width, int screen_height);
extern void mouse64_get_pos(int *x, int *y);
extern int  mouse64_get_left(void);
extern int  mouse64_get_right(void);
extern int  mouse64_get_wheel(void);
extern int  usb64_mouse_get_wheel(void);
extern int  usb64_tablet_get_wheel(void);

static int      g_last_mouse_x = -100000;
static int      g_last_mouse_y = -100000;
static uint32_t g_last_buttons = 0xFFFFFFFFu;

static uint32_t mouse_buttons(void)
{
    uint32_t b = 0;
    if (usb64_tablet_available()) {
        int l = 0, r = 0;
        usb64_tablet_get(0, 0, &l, &r);
        if (l) b |= 1u;
        if (r) b |= 2u;
    }
    if (usb64_mouse_available()) {
        int l = 0, r = 0;
        usb64_mouse_get(0, 0, &l, &r);
        if (l) b |= 1u;
        if (r) b |= 2u;
    } else if (xhci64_present() && xhci64_mouse_available()) {
        int l = 0, r = 0;
        xhci64_mouse_get(0, 0, &l, &r);
        if (l) b |= 1u;
        if (r) b |= 2u;
    }
    if (mouse64_get_left())  b |= 1u;
    if (mouse64_get_right()) b |= 2u;
    return b;
}

static void mouse_snapshot(int *x, int *y, uint32_t *buttons)
{
    const fb_desc_t *d = gfx64_fb_desc();
    int w = d ? (int)d->width : 1024;
    int h = d ? (int)d->height : 768;

    /* 与 64 位桌面输入层保持同一优先级：tablet -> USB -> PS/2。
     * ps2mouse64 坐标是绝对坐标，USB 鼠标坐标也是绝对坐标。 */
    if (usb64_tablet_available()) {
        int l = 0, r = 0;
        usb64_tablet_get(x, y, &l, &r);
    } else if (usb64_mouse_available()) {
        int l = 0, r = 0;
        usb64_mouse_get(x, y, &l, &r);
    } else if (xhci64_present() && xhci64_mouse_available()) {
        /* XHCI 鼠标报告是增量，不是绝对坐标；在 syscall 侧累计并钳制，
         * 让 ring3 用户桌面拿到和内核桌面一致的光标位置。 */
        static int xhci_cx = -1, xhci_cy = -1;
        if (xhci_cx < 0) { xhci_cx = w / 2; xhci_cy = h / 2; }
        int dx = 0, dy = 0;
        xhci64_mouse_get(&dx, &dy, 0, 0);
        xhci_cx += dx;
        xhci_cy += dy;
        if (xhci_cx < 0) xhci_cx = 0;
        if (xhci_cy < 0) xhci_cy = 0;
        if (xhci_cx > w - 1) xhci_cx = w - 1;
        if (xhci_cy > h - 1) xhci_cy = h - 1;
        *x = xhci_cx;
        *y = xhci_cy;
    } else {
        mouse64_update(w, h);
        mouse64_get_pos(x, y);
    }
    *buttons = mouse_buttons();
}

extern int usb64_kbd_get_mod(void);
extern int keyboard64_get_mod(void);

int64_t sys_input64_poll(int64_t user_buf, int64_t force,
                         int64_t unused2, int64_t unused3)
{
    (void)unused2; (void)unused3;

    if (!user_buf) return -1;
    if (user_process_get_current_pid() <= 0) return -1;
    /* K2.1: ring3 桌面成为唯一前台后，内核桌面主循环不再运行；USB 输入
     * （UHCI/EHCI/XHCI）必须在 SYS_INPUT_POLL 里自己泵，否则 USB 鼠标/
     * 平板/键盘永远收不到新报告。这里处于正常的用户 syscall 上下文。 */
    usb64_poll();

    int x, y;
    uint32_t buttons;
    mouse_snapshot(&x, &y, &buttons);

    input_uapi_event_t ev;
    char key = 0;
    int have_key = 0;

    /* USB 键盘优先（QEMU 常用 usb-kbd）；没有 USB 时回落到 PS/2。 */
    /* 8042 轮询兜底：owner 期间 IRQ1 不来时，键值仍会堆在输出缓冲。 */
    keyboard64_poll();

    /* 只看队列，不用 usb64_kbd_available() 作门：XHCI 设备 state 可能
     * 不是 2，但 HID 报告已经经 usb64_kbd_report_inject 推进全局队列。 */
    int kbd_mod = 0;
    if (usb64_kbd_haschar()) {
        key = (char)usb64_kbd_getchar();
        kbd_mod = usb64_kbd_get_mod();
        have_key = 1;
    } else if (keyboard64_haschar()) {
        key = (char)keyboard64_getchar();
        kbd_mod = keyboard64_get_mod();
        have_key = 1;
    }

    if (have_key) {
        ev.type = INPUT_UAPI_KEY;
        ev.code = (uint32_t)(unsigned char)key;
        ev.x = x;
        ev.y = y;
        /* S3b-5: 键盘事件 buttons 原为鼠标按钮；高 4 位附加修饰键，
         * 供 ring3 desk_shell 识别 Ctrl+Space 切换输入法。 */
        ev.buttons = (buttons & ~INPUT_UAPI_MOD_MASK) |
                     ((uint32_t)kbd_mod << 8);
        if (copy_to_user((void *)(uintptr_t)user_buf, &ev, sizeof(ev)) != 0)
            return -1;
        return 1;
    }

    /* P2-2: 滚轮与坐标/按键同一优先级消费：tablet -> USB -> PS/2。
     * 放在键盘分支之后，避免有按键事件时消费掉滚轮增量却未上报。 */
    int wheel = 0;
    if (usb64_tablet_available()) wheel = usb64_tablet_get_wheel();
    else if (usb64_mouse_available()) wheel = usb64_mouse_get_wheel();
    else if (!(xhci64_present() && xhci64_mouse_available()))
        wheel = mouse64_get_wheel();

    if (force || x != g_last_mouse_x || y != g_last_mouse_y ||
        buttons != g_last_buttons || wheel != 0) {
        g_last_mouse_x = x;
        g_last_mouse_y = y;
        g_last_buttons = buttons;
        ev.type = INPUT_UAPI_MOUSE;
        ev.code = (uint32_t)(int32_t)wheel;
        ev.x = x;
        ev.y = y;
        ev.buttons = buttons;
        if (copy_to_user((void *)(uintptr_t)user_buf, &ev, sizeof(ev)) != 0)
            return -1;
        return 1;
    }

    return 0;
}
