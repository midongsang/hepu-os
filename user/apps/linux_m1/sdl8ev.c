/* M2-05 探针：8bpp 影子面 + 事件流取证。
 * graywin 在 WaitEvent 循环里只要收到「任意非特殊键的 KEYDOWN」就会
 * done=1 退出（源码里 case SDL_KEYDOWN 落穿到 case SDL_QUIT）。
 * 这里把每个事件的 type/键码打出来，判断是不是有幽灵按键。
 */
#include <stdio.h>
#include <SDL.h>

int main(void)
{
	SDL_Surface *s;
	SDL_Event e;
	int n = 0;

	if (SDL_Init(SDL_INIT_VIDEO) < 0) {
		printf("[E] init fail: %s\n", SDL_GetError());
		return 1;
	}
	s = SDL_SetVideoMode(640, 480, 8, SDL_SWSURFACE);
	if (!s) {
		printf("[E] mode fail: %s\n", SDL_GetError());
		return 2;
	}
	SDL_FillRect(s, NULL, 8);
	SDL_UpdateRect(s, 0, 0, 0, 0);
	printf("[E] mode %dx%d bpp=%d, wait events 6s\n",
	       s->w, s->h, s->format->BitsPerPixel);

	while (n < 40) {
		if (!SDL_WaitEvent(&e)) {
			printf("[E] WaitEvent returned 0\n");
			break;
		}
		printf("[E] %d: type=%d\n", n, (int)e.type);
		if (e.type == SDL_KEYDOWN) {
			printf("[E]   keydown sym=%d scan=%d\n",
			       (int)e.key.keysym.sym, (int)e.key.keysym.scancode);
		}
		if (e.type == SDL_MOUSEMOTION) {
			printf("[E]   motion %d,%d\n", e.motion.x, e.motion.y);
		}
		if (e.type == SDL_QUIT) {
			printf("[E]   QUIT\n");
			break;
		}
		n++;
	}
	printf("[E] done, %d events\n", n);
	SDL_Quit();
	return 0;
}