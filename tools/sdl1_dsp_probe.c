#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "SDL.h"

static volatile int callbacks = 0;
static unsigned int phase = 0;

static void fill_audio(void *ud, Uint8 *stream, int len)
{
    (void)ud;
    Sint16 *out = (Sint16 *)stream;
    int samples = len / 4;
    int i;
    unsigned int step = (440u << 16) / 44100u;
    for (i = 0; i < samples; i++) {
        phase += step;
        Sint16 v = (Sint16)((phase & 0xFFFFu) - 32768);
        out[i * 2] = v;
        out[i * 2 + 1] = v;
    }
    callbacks++;
}

int main(void)
{
    SDL_AudioSpec want, got;
    char name[64];
    int waited;
    setvbuf(stdout, NULL, _IONBF, 0);
    setenv("SDL_AUDIODRIVER", "dsp", 1);
    printf("[SDL1P] begin\n");
    if (SDL_Init(SDL_INIT_AUDIO) != 0) {
        printf("[SDL1P] SDL_Init FAIL: %s\n", SDL_GetError());
        return 2;
    }
    if (SDL_AudioDriverName(name, sizeof(name)) == NULL) {
        printf("[SDL1P] driver name FAIL: %s\n", SDL_GetError());
        SDL_Quit();
        return 3;
    }
    printf("[SDL1P] driver=%s\n", name);
    memset(&want, 0, sizeof(want));
    want.freq = 44100;
    want.format = AUDIO_S16SYS;
    want.channels = 2;
    want.samples = 1024;
    want.callback = fill_audio;
    if (SDL_OpenAudio(&want, &got) != 0) {
        printf("[SDL1P] OpenAudio FAIL: %s\n", SDL_GetError());
        SDL_Quit();
        return 4;
    }
    printf("[SDL1P] opened freq=%u fmt=0x%x ch=%u samples=%u size=%u\n",
           (unsigned)got.freq, (unsigned)got.format, (unsigned)got.channels,
           (unsigned)got.samples, (unsigned)got.size);
    SDL_PauseAudio(0);
    for (waited = 0; callbacks < 70 && waited < 6000; waited++) {
        usleep(20000);
    }
    printf("[SDL1P] callbacks=%d\n", callbacks);
    SDL_CloseAudio();
    SDL_Quit();
    printf("[SDL1P] %s\n", callbacks >= 70 ? "PASS" : "FAIL");
    return callbacks >= 70 ? 0 : 5;
}
