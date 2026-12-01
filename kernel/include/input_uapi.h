#ifndef HEPU_INPUT_UAPI_H
#define HEPU_INPUT_UAPI_H

#include <stdint.h>

/* ring3 输入事件 ABI（32 位 SYS_INPUT_POLL 使用）。
 *
 * 布局固定为 20 字节：type/code/x/y/buttons 各 4 字节。用户态头文件
 * user/libhepu/include/hepu/input.h 必须逐字段保持一致，不能单独加字段。
 */
typedef struct input_uapi_event {
    uint32_t type;      /* INPUT_UAPI_KEY / INPUT_UAPI_MOUSE */
    uint32_t code;      /* 键盘：ASCII；鼠标：0 */
    int32_t  x;         /* 鼠标绝对 X；键盘事件时为当前鼠标位置 */
    int32_t  y;
    uint32_t buttons;   /* 鼠标按钮位图；键盘事件时为当前按钮 */
} input_uapi_event_t;

#define INPUT_UAPI_KEY    1u
#define INPUT_UAPI_MOUSE  2u

#endif /* HEPU_INPUT_UAPI_H */
