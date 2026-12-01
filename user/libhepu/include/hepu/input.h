#ifndef HEPU_INPUT_H
#define HEPU_INPUT_H

#include <stdint.h>

/* 与 kernel/include/input_uapi.h 逐字段一致；20 字节。 */
typedef struct {
    uint32_t type;
    uint32_t code;
    int32_t  x;
    int32_t  y;
    uint32_t buttons;
} hepu_input_event_t;

#define HEPU_INPUT_KEY   1u
#define HEPU_INPUT_MOUSE 2u
#define HEPU_MOUSE_LEFT   0x01u
#define HEPU_MOUSE_RIGHT  0x02u
#define HEPU_MOUSE_MIDDLE 0x04u

#endif /* HEPU_INPUT_H */
