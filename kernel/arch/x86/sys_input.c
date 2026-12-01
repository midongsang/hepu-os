/* 32 位输入事件 syscall（P3：用户态桌面输入闭环）
 *
 * 键盘驱动仍在内核 IRQ1/底半部里维护 ASCII 缓冲，鼠标仍由 IRQ12/轮询更新
 * mouse_state。这里不重造设备层，只把两者归一成一条 ring3 可读的事件：
 *   SYS_INPUT_POLL(buf, force) -> 1 有事件 / 0 无事件 / -1 参数错误
 *
 * 事件结构见 kernel/include/input_uapi.h，布局 20 字节，与 libhepu 的
 * hepu_input_event_t 保持一致。force=1 时即使鼠标没动也回一次当前快照，
 * 让刚接管的用户桌面能把光标画在正确位置。
 */

#include <stdint.h>
#include <process.h>
#include "input_uapi.h"
#include "keyboard.h"
#include "mouse.h"

extern void softirq_run(void);
extern void mouse_poll_aux(void);
extern uint32_t copy_to_user(void *dst, const void *src, uint32_t n);
extern process_t *current;

/* 上一次已上报的鼠标快照。初值故意设成屏幕外，保证第一次 poll 有事件。 */
static int      g_last_mouse_x = -100000;
static int      g_last_mouse_y = -100000;
static uint32_t g_last_buttons = 0xFFFFFFFFu;

uint32_t sys_input_poll(uint32_t user_buf, uint32_t force,
                        uint32_t unused2, uint32_t unused3)
{
    (void)unused2; (void)unused3;

    if (!user_buf) return (uint32_t)-1;
    if (!current) return (uint32_t)-1;

    /* 把顶半部排空：键盘 raw 扫描码 -> ASCII 缓冲；鼠标 8042 FIFO -> 状态。
     * 这两步都是既有驱动的底半部入口，不改变原中断/轮询路径。 */
    softirq_run();
    mouse_poll_aux();

    input_uapi_event_t ev;
    char c;
    if (keyboard_user_try_getchar(&c)) {
        ev.type = INPUT_UAPI_KEY;
        ev.code = (uint32_t)(unsigned char)c;
        ev.x = mouse_get_x();
        ev.y = mouse_get_y();
        ev.buttons = (uint32_t)mouse_get_buttons();
        if (copy_to_user((void *)(uintptr_t)user_buf, &ev, sizeof(ev)) != 0)
            return (uint32_t)-1;
        return 1;
    }

    int x = mouse_get_x();
    int y = mouse_get_y();
    uint32_t buttons = (uint32_t)mouse_get_buttons();
    if (force || x != g_last_mouse_x || y != g_last_mouse_y ||
        buttons != g_last_buttons) {
        g_last_mouse_x = x;
        g_last_mouse_y = y;
        g_last_buttons = buttons;
        ev.type = INPUT_UAPI_MOUSE;
        ev.code = 0;
        ev.x = x;
        ev.y = y;
        ev.buttons = buttons;
        if (copy_to_user((void *)(uintptr_t)user_buf, &ev, sizeof(ev)) != 0)
            return (uint32_t)-1;
        return 1;
    }

    return 0;
}
