#ifndef WP_JPEG_H
#define WP_JPEG_H

#include <stdint.h>

/* ring3 JPEG 解码（P2-1b）：与 hpdesk jpeg64.h 同源的 stb_image JPEG-only 后端。
 * 输入限制 2MB / 输出限制 1600x900（与 PNG 壁纸/缩略图上限一致）；输出 4 通道 RGBA，
 * 像素指针位于按需 SYS_BRK 分配的解码 arena 中，下一次 wp_jpeg_decode_file 会重置。 */
typedef struct {
    int width;
    int height;
    const uint8_t *pixels;   /* RGBA8888 */
} wp_jpeg_image_t;

/* 0 = 成功；负值 = 失败（-1 读文件/内存，-2 非 JPEG 或解码失败，-3 尺寸超限） */
int wp_jpeg_decode_file(const char *path, wp_jpeg_image_t *out);
uint32_t wp_jpeg_rgb_at(const wp_jpeg_image_t *img, int x, int y);

#endif
