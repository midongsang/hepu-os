#ifndef HEPU_INPUT_UAPI_H
#define HEPU_INPUT_UAPI_H

#include <stdint.h>

/* ring3 输入事件 ABI（32 位 SYS_INPUT_POLL 使用）。
 *
 * 布局固定为 20 字节：type/code/x/y/buttons 各 4 字节。用户态头文件
 * user/libhepu/include/hepu/input.h 必须逐字段保持一致，不能单独加字段。
 *
 * P2-2: 64 位 SYS_INPUT_POLL 的鼠标事件把 signed 滚轮增量放在 code
 * （正=上滚，负=下滚），不改变结构大小；32 位遗留 sys_input.c 恒为 0。
 * buttons 低 8 位仍为鼠标按钮，高 4 位在键盘事件中携带修饰键。
 */
typedef struct input_uapi_event {
    uint32_t type;      /* INPUT_UAPI_KEY / INPUT_UAPI_MOUSE */
    uint32_t code;      /* 键盘：ASCII；鼠标：signed 滚轮增量（0=无滚轮） */
    int32_t  x;         /* 鼠标绝对 X；键盘事件时为当前鼠标位置 */
    int32_t  y;
    uint32_t buttons;   /* 鼠标按钮位图；键盘事件时为当前按钮 */
} input_uapi_event_t;

#define INPUT_UAPI_KEY    1u
#define INPUT_UAPI_MOUSE  2u
/* S3b-5: 键盘事件在 buttons 高位携带修饰键（低 8 位仍为鼠标按钮）。
 * 与 keyboard64_get_mod()/usb64_kbd_get_mod() 位定义一致。 */
#define INPUT_UAPI_MOD_CTRL  0x100u
#define INPUT_UAPI_MOD_SHIFT 0x200u
#define INPUT_UAPI_MOD_ALT   0x400u
#define INPUT_UAPI_MOD_WIN   0x800u
#define INPUT_UAPI_MOD_MASK  0xF00u

#endif /* HEPU_INPUT_UAPI_H */
