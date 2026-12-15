/* M2-06 探针：真 Mesa（Debian libOSMesa 20.3.5，gallium swrast）在 HepuOS 上
 * 渲染一个旋转三角形，并把结果直接 blit 到 /dev/fb0。
 *
 * 为什么是 OSMesa：M2-07（真 Xorg）还没做，OSMesa 不需要任何窗口系统，只靠
 * 一块内存缓冲就能跑完整 GL 管线 —— 用来先把 pthread/futex/mmap/dlopen/TLS
 * 这条链压出来，再往 GLX 推进。
 *
 * 只声明用到的 GL 入口，避免依赖 sysroot 里没有的 GL 头文件。
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <math.h>
#include <sys/mman.h>
#include <sys/time.h>
#include <time.h>

typedef void *OSMesaContext;

extern OSMesaContext OSMesaCreateContext(unsigned int format, OSMesaContext sharelist);
extern unsigned char OSMesaMakeCurrent(OSMesaContext ctx, void *buffer,
                                       unsigned int type, int width, int height);
extern void OSMesaDestroyContext(OSMesaContext ctx);
extern const char *OSMesaGetProcAddress(const char *name);

extern void glClearColor(float, float, float, float);
extern void glClear(unsigned int);
extern void glEnable(unsigned int);
extern void glDisable(unsigned int);
extern void glViewport(int, int, int, int);
extern void glMatrixMode(unsigned int);
extern void glLoadIdentity(void);
extern void glFrustum(double, double, double, double, double, double);
extern void glTranslatef(float, float, float);
extern void glRotatef(float, float, float, float);
extern void glBegin(unsigned int);
extern void glEnd(void);
extern void glColor3f(float, float, float);
extern void glVertex3f(float, float, float);
extern void glFinish(void);
extern void glFlush(void);

#define GL_COLOR_BUFFER_BIT 0x00004000
#define GL_DEPTH_BUFFER_BIT 0x00000100
#define GL_TRIANGLES 0x0004
#define GL_PROJECTION 0x1701
#define GL_MODELVIEW 0x1700
#define GL_DEPTH_TEST 0x0B71

#define FB_W 1024
#define FB_H 768
#define OSMESA_RGBA 0x1908

static double now_ms(void)
{
    struct timeval tv;
    gettimeofday(&tv, 0);
    return tv.tv_sec * 1000.0 + tv.tv_usec / 1000.0;
}

int main(void)
{
    fprintf(stderr, "[gl] start, proc addr OSMesaCreateContext=%p\n",
            (void *)OSMesaCreateContext);

    unsigned char *buf = malloc(FB_W * FB_H * 4);
    if (!buf) { fprintf(stderr, "[gl] buf malloc failed\n"); return 2; }

    OSMesaContext ctx = OSMesaCreateContext(OSMESA_RGBA, 0);
    if (!ctx) { fprintf(stderr, "[gl] OSMesaCreateContext failed\n"); return 3; }
    fprintf(stderr, "[gl] context ok\n");

    if (!OSMesaMakeCurrent(ctx, buf, 0x1401 /* GL_UNSIGNED_BYTE */, FB_W, FB_H)) {
        fprintf(stderr, "[gl] MakeCurrent failed\n");
        return 4;
    }
    fprintf(stderr, "[gl] make current ok\n");

    int fb = open("/dev/fb0", O_RDWR);
    if (fb < 0) { fprintf(stderr, "[gl] open /dev/fb0 failed\n"); return 5; }
    void *fbm = mmap(0, FB_W * FB_H * 4, PROT_READ | PROT_WRITE, MAP_SHARED, fb, 0);
    if (fbm == MAP_FAILED) { fprintf(stderr, "[gl] mmap fb failed\n"); return 6; }
    fprintf(stderr, "[gl] fb mapped ok\n");

    glViewport(0, 0, FB_W, FB_H);
    glEnable(GL_DEPTH_TEST);

    int frames = 0;
    double t_start = now_ms();
    fprintf(stderr, "[gl] t0=%.0f ms\n", t_start);
    for (;; frames++) {   /* 一直转，持续出画给外部抓屏 */
        glClearColor(0.05f, 0.05f, 0.12f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

        glMatrixMode(GL_PROJECTION);
        glLoadIdentity();
        glFrustum(-1.0, 1.0, -0.75, 0.75, 1.5, 20.0);
        glMatrixMode(GL_MODELVIEW);
        glLoadIdentity();
        glTranslatef(0.0f, 0.0f, -4.0f);
        glRotatef((float)(frames * 8), 0.0f, 1.0f, 0.0f);

        glBegin(GL_TRIANGLES);
        glColor3f(1.0f, 0.2f, 0.2f); glVertex3f(0.0f, 0.9f, 0.0f);
        glColor3f(0.2f, 1.0f, 0.2f); glVertex3f(-0.9f, -0.8f, 0.0f);
        glColor3f(0.2f, 0.4f, 1.0f); glVertex3f(0.9f, -0.8f, 0.0f);
        glEnd();
        glFinish();

        memcpy(fbm, buf, FB_W * FB_H * 4);
        if (frames == 300) {
            double dt = now_ms() - t_start;
            fprintf(stderr, "[gl] 300 frames in %.0f ms -> %.1f fps\n", dt,
                    dt > 0 ? 300000.0 / dt : 0.0);
            double before = now_ms();
            long w0 = (long)time(0);
            sleep(10);
            fprintf(stderr, "[gl] sleep(10): mono=%.0f ms wall=%ld s\n",
                    now_ms() - before, (long)time(0) - w0);
        }
        if ((frames % 50) == 0) {
            unsigned long sum = 0;
            for (int i = 0; i < FB_W * FB_H * 4; i += 64) sum += buf[i];
            fprintf(stderr, "[gl] frame=%d sum=%lu\n", frames, sum);
        }
    }
    /* 画面自证：缓冲区里非零像素数量 + 整幅校验和。全黑说明 GL 管线没真跑。 */
    {
        unsigned long nz = 0, sum = 0;
        for (int i = 0; i < FB_W * FB_H * 4; i += 4) {
            unsigned v = buf[i] + buf[i + 1] + buf[i + 2];
            if (v) nz++;
            sum += v;
        }
        fprintf(stderr, "[gl] nonzero px=%lu/%d sum=%lu\n", nz, FB_W * FB_H, sum);
    }

    OSMesaDestroyContext(ctx);
    fprintf(stderr, "[gl] done\n");
    return 0;
}