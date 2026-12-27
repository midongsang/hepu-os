#ifndef HEPU_INPUT_H
#define HEPU_INPUT_H

#include <stdint.h>

/* 与 kernel/include/input_uapi.h 逐字段一致；20 字节。 */
typedef struct {
    uint32_t type;
    uint32_t code;      /* 鼠标事件：signed 滚轮增量（正=上滚，负=下滚） */
    int32_t  x;
    int32_t  y;
    uint32_t buttons;
} hepu_input_event_t;

#define HEPU_INPUT_KEY   1u
#define HEPU_INPUT_MOUSE 2u
#define HEPU_MOUSE_LEFT   0x01u
#define HEPU_MOUSE_RIGHT  0x02u
#define HEPU_MOUSE_MIDDLE 0x04u
/* S3b-5: 键盘事件 buttons 高位修饰键 */
#define HEPU_MOD_CTRL   0x100u
#define HEPU_MOD_SHIFT  0x200u
#define HEPU_MOD_ALT    0x400u
#define HEPU_INPUT_WHEEL_UP   1
#define HEPU_INPUT_WHEEL_DOWN (-1)

#endif /* HEPU_INPUT_H */
