/* Minimal SDL2 dsp-backend probe (32-bit dynamic, guest libc + /root/xash/libSDL2). */
typedef unsigned int Uint32; typedef unsigned short Uint16; typedef unsigned char Uint8;
typedef struct SDL_AudioSpec {
    int freq; Uint16 format; Uint8 channels; Uint8 silence;
    Uint16 samples; Uint16 padding; Uint32 size;
    void (*callback)(void *userdata, Uint8 *stream, int len);
    void *userdata;
} SDL_AudioSpec;
extern int SDL_Init(Uint32 flags);
extern void SDL_Quit(void);
extern int SDL_OpenAudio(SDL_AudioSpec *desired, SDL_AudioSpec *obtained);
extern void SDL_PauseAudio(int pause_on);
extern void SDL_CloseAudio(void);
extern const char *SDL_GetCurrentAudioDriver(void);
extern const char *SDL_GetError(void);
extern int setenv(const char *, const char *, int);
extern int usleep(unsigned int);
extern int printf(const char *, ...);
extern int fflush(void *);

static volatile unsigned cb_count;
static Uint32 phase;
static int g_rate;
static void audio_cb(void *ud, Uint8 *stream, int len)
{
    (void)ud;
    unsigned frames = (unsigned)len / 4;
    short *p = (short *)stream;
    unsigned step = (440u << 16) / (unsigned)g_rate;
    for (unsigned i = 0; i < frames; i++) {
        Uint32 tri = phase & 0xFFFFu;
        int t = (tri & 0x8000u) ? (0x7FFF - (int)(tri & 0x7FFFu)) : (int)(tri & 0x7FFFu);
        short s = (short)((t - 16384) * 3 / 4);
        p[i * 2] = s; p[i * 2 + 1] = s;
        phase += step;
    }
    cb_count++;
}

int main(void)
{
    SDL_AudioSpec want, got;
    printf("[SDLP] begin\n"); fflush((void*)0);
    setenv("SDL_AUDIODRIVER", "dsp", 1);
    if (SDL_Init(0x10u) != 0) {
        printf("[SDLP] SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }
    printf("[SDLP] driver=%s\n", SDL_GetCurrentAudioDriver() ? SDL_GetCurrentAudioDriver() : "(null)"); fflush((void*)0);
    want.freq = 44100; want.format = 0x8010; want.channels = 2; want.silence = 0;
    want.samples = 1024; want.padding = 0; want.size = 0; want.callback = audio_cb; want.userdata = 0;
    got = want;
    if (SDL_OpenAudio(&want, &got) != 0) {
        printf("[SDLP] SDL_OpenAudio failed: %s\n", SDL_GetError());
        SDL_Quit();
        return 2;
    }
    g_rate = got.freq;
    printf("[SDLP] opened freq=%d fmt=0x%x ch=%d samples=%d\n", got.freq, got.format, got.channels, got.samples); fflush((void*)0);
    printf("[SDLP] pause0\n"); fflush((void*)0);
    SDL_PauseAudio(0);
    printf("[SDLP] sleep\n"); fflush((void*)0);
    usleep(1500000);
    printf("[SDLP] wake cb=%u\n", cb_count); fflush((void*)0);
    SDL_PauseAudio(1);
    printf("[SDLP] pause1\n"); fflush((void*)0);
    SDL_CloseAudio();
    printf("[SDLP] closed\n"); fflush((void*)0);
    SDL_Quit();
    printf("[SDLP] quit\n"); fflush((void*)0);
    printf("[SDLP] callbacks=%u\n", cb_count);
    if (cb_count == 0) { printf("[SDLP] FAIL\n"); return 3; }
    printf("[SDLP] PASS\n");
    return 0;
}
