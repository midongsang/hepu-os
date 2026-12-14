/* M2-05 探针：请求 8bpp 调色板模式，看 SDL 能不能给到影子面。
 * 本机 /dev/fb0 只接受 32bpp（见 fbmodes.c），所以这里期望看到：
 *   - SDL_SetVideoMode 非 NULL
 *   - 返回面是 8bpp（影子面），不是硬件 32bpp
 *   - 顶层标志里没有 SDL_HWSURFACE
 */
#include <stdio.h>
#include <SDL.h>

int main(void)
{
	SDL_Surface *s;

	if (SDL_Init(SDL_INIT_VIDEO) < 0) {
		printf("[P] SDL_Init failed: %s\n", SDL_GetError());
		return 1;
	}
	s = SDL_SetVideoMode(640, 480, 8, SDL_SWSURFACE);
	if (!s) {
		printf("[P] SetVideoMode(640x480x8) = NULL, err=%s\n",
		       SDL_GetError());
		return 2;
	}
	printf("[P] surface ok: %dx%d bpp=%d flags=0x%x\n",
	       s->w, s->h, s->format->BitsPerPixel, (unsigned)s->flags);
	printf("[P] is_shadow=%d palette=%p\n",
	       (s->flags & SDL_HWSURFACE) ? 0 : 1,
	       (void *)s->format->palette);

	/* 真画一帧：三条横带，索引 15 / 200 / 4（dither 调色板里色差明显） */
	{
		SDL_Rect r;
		r.x = 0; r.y = 0;    r.w = s->w; r.h = s->h / 3;
		SDL_FillRect(s, &r, 15);
		r.y = s->h / 3;      r.h = s->h / 3;
		SDL_FillRect(s, &r, 200);
		r.y = (s->h / 3) * 2; r.h = s->h - r.y;
		SDL_FillRect(s, &r, 4);

		printf("[P] palette 15=(%d,%d,%d) 200=(%d,%d,%d) 4=(%d,%d,%d)\n",
		       s->format->palette->colors[15].r,
		       s->format->palette->colors[15].g,
		       s->format->palette->colors[15].b,
		       s->format->palette->colors[200].r,
		       s->format->palette->colors[200].g,
		       s->format->palette->colors[200].b,
		       s->format->palette->colors[4].r,
		       s->format->palette->colors[4].g,
		       s->format->palette->colors[4].b);
	}
	SDL_UpdateRect(s, 0, 0, 0, 0);
	printf("[P] filled 3 bands + UpdateRect done, holding 4s\n");

	/* 停在这儿让取证脚本抓屏 */
	SDL_Delay(4000);

	SDL_Quit();
	return 0;
}