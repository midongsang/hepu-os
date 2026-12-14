/* M2-05：查 /dev/fb0 到底支持哪些 bpp —— graywin 请求 8bpp 却画不出东西，
 * 先确认是内核拒绝降级还是 SDL 侧算错。 */
#include <stdio.h>
int ioctl(int fd, unsigned long req, ...);
/* 不用 <linux/fb.h>：它链到 <asm/ioctls.h>，i386 sysroot 里没装。
 * 下面这些结构/常量来自 Linux 的 fb.h，布局与内核一致。 */
struct fb_bitfield { unsigned int offset, length, msb_right; };
struct fb_var_screeninfo {
    unsigned int xres, yres, xres_virtual, yres_virtual;
    unsigned int xoffset, yoffset, bits_per_pixel, grayscale;
    struct fb_bitfield red, green, blue, transp;
    unsigned int nonstd, activate, height, width, accel_flags;
    unsigned int pixclock, left_margin, right_margin, upper_margin, lower_margin;
    unsigned int hsync_len, vsync_len, sync, vmode, rotate, colorspace;
    unsigned int reserved[4];
};
#define FBIOGET_VSCREENINFO 0x4600
#define FBIOPUT_VSCREENINFO 0x4601
int main(void) {
    int fd = open("/dev/fb0", 2);
    printf("[FB] fd=%d\n", fd);
    if (fd < 0) return 1;
    struct fb_var_screeninfo vi;
    if (ioctl(fd, FBIOGET_VSCREENINFO, &vi) < 0) { printf("[FB] get fail\n"); return 1; }
    printf("[FB] cur %dx%d bpp=%d\n", vi.xres, vi.yres, vi.bits_per_pixel);
    int want[3] = {8, 16, 32};
    for (int i = 0; i < 3; i++) {
        struct fb_var_screeninfo s;
        ioctl(fd, FBIOGET_VSCREENINFO, &s);
        s.xres = 640; s.yres = 480;
        s.xres_virtual = 640; s.yres_virtual = 480;
        s.bits_per_pixel = want[i];
        int r = ioctl(fd, FBIOPUT_VSCREENINFO, &s);
        struct fb_var_screeninfo g;
        ioctl(fd, FBIOGET_VSCREENINFO, &g);
        printf("[FB] try bpp=%d r=%d actual bpp=%d %dx%d\n",
               want[i], r, g.bits_per_pixel, g.xres, g.yres);
    }
    return 0;
}
