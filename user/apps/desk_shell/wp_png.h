#ifndef HEPU_WP_PNG_H
#define HEPU_WP_PNG_H

#include <stdint.h>

/* ring3 桌面壁纸 PNG 解码：仅处理 8-bit、非隔行 PNG（灰度/RGB/调色板/灰度+A/RGBA）。
 * 解码结果驻留在 wp_png.c 的静态缓冲区中，下一次解码会覆盖；调用方不要长期保留。 */
#define WP_PNG_MAX_W 1600
#define WP_PNG_MAX_H 900

typedef struct {
    int width;
    int height;
    int channels;
    int color_type;
    int stride;                 /* 每行像素字节数（紧密排列，无滤波字节） */
    const uint8_t *pixels;      /* 指向静态缓冲区，像素数据为原始通道 */
    uint32_t palette[256];      /* 0x00RRGGBB（color_type==3 时使用） */
    int palette_count;
} wp_png_image_t;

/* 返回 0 成功；-1 打开/读取失败；-2 PNG 结构或格式不支持；-3 deflate/滤波失败。 */
int wp_png_decode_file(const char *path, wp_png_image_t *out);
uint32_t wp_png_rgb_at(const wp_png_image_t *img, int x, int y);

#endif