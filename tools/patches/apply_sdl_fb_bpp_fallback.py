#!/usr/bin/env python3
"""M2-05：fb 只认 32bpp 时，让 SDL 退回「硬件原 bpp + 请求尺寸」。

背景：HepuOS 的 /dev/fb0 只接受启动时的 bpp（实测 8/16 → EINVAL，32 → ok）。
SDL 1.2 的 FB_SetVideoMode 在 FBIOPUT_VSCREENINFO 连续失败两次后直接
return NULL，于是所有请求 8bpp/16bpp 的现成程序都拿不到视频模式。

改法：第二次失败后再试一次 —— 保留请求的 xres/yres，把 bpp 与颜色掩码
换回硬件当前值。这样 FB_SetVideoMode 成功返回 32bpp 硬件面，SDL core
自己的 shadow surface 机制（SDL_video.c：SDL_VideoSurface->bpp != bpp 时
建 SDL_ShadowSurface）会按请求的 bpp 建影子面，并在 SDL_UpdateRects 里
做格式转换。不动内核，也不改 SDL 的公开语义。

用法: apply_sdl_fb_bpp_fallback.py <SDL 源码根>
幂等：重复执行不会叠加。
"""
import os
import sys

root = sys.argv[1]
fb = os.path.join(root, 'src/video/fbcon/SDL_fbvideo.c')

OLD = """		if ( !shadow_fb &&
				ioctl(console_fd, FBIOPUT_VSCREENINFO, &vinfo) < 0 ) {
			vinfo.yres_virtual = height;
			if ( ioctl(console_fd, FBIOPUT_VSCREENINFO, &vinfo) < 0 ) {
				SDL_SetError("Couldn't set console screen info");
				return(NULL);
			}
		}"""

NEW = """		if ( !shadow_fb &&
				ioctl(console_fd, FBIOPUT_VSCREENINFO, &vinfo) < 0 ) {
			vinfo.yres_virtual = height;
			if ( ioctl(console_fd, FBIOPUT_VSCREENINFO, &vinfo) < 0 ) {
				/* HEPU_BPP_FALLBACK: 本机 fb 只接受既有 bpp。
				 * 保住请求的分辨率，bpp 退回硬件当前值，
				 * 由 SDL core 的 shadow surface 做转换。 */
				struct fb_var_screeninfo cur;
				int want_bpp = vinfo.bits_per_pixel;
				if ( ioctl(console_fd, FBIOGET_VSCREENINFO, &cur) < 0 ) {
					SDL_SetError("Couldn't set console screen info");
					return(NULL);
				}
				vinfo.bits_per_pixel = cur.bits_per_pixel;
				vinfo.red = cur.red;
				vinfo.green = cur.green;
				vinfo.blue = cur.blue;
				vinfo.transp = cur.transp;
				vinfo.yres_virtual = height;
				if ( ioctl(console_fd, FBIOPUT_VSCREENINFO, &vinfo) < 0 ) {
					SDL_SetError("Couldn't set console screen info");
					return(NULL);
				}
				printf("[HEPU] fb: %dbpp rejected, using %dbpp + shadow\\n",
					want_bpp, vinfo.bits_per_pixel);
			}
		}"""

src = open(fb).read()
if 'HEPU_BPP_FALLBACK' in src:
    print('[bpp-fallback] already applied')
    sys.exit(0)
if OLD not in src:
    print('[bpp-fallback] ERROR: anchor not found in %s' % fb)
    sys.exit(1)
open(fb, 'w').write(src.replace(OLD, NEW, 1))
print('[bpp-fallback] applied to %s' % fb)