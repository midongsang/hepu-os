#ifndef HEPU_FB_H
#define HEPU_FB_H

#include <stdint.h>

/* 与 kernel/shared/gfx/display_backend.h 的 fb_desc_t 逐字段一致。
 * 32 位 i386 ABI 下该结构为 32 字节；不要在这里额外加字段。 */
typedef struct {
    uint64_t phys;
    uint32_t width;
    uint32_t height;
    uint32_t pitch;
    uint32_t bpp;
    uint32_t format;
    uint32_t flags;
} hepu_fb_desc_t;

#define HEPU_FB_FLAG_DOUBLE_BUFFERED 0x1u

#endif /* HEPU_FB_H */
