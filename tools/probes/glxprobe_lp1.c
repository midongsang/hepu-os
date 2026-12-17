#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <GL/gl.h>
#include <GL/glx.h>
#include <stdio.h>
#include <unistd.h>
#include <time.h>
#include <stdlib.h>
static long long now_ms(void){ struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return (long long)ts.tv_sec*1000 + ts.tv_nsec/1000000; }
int main(void){
    /* LP_NUM_THREADS=0：llvmpipe 不建 worker 线程（QEMU TCG 下最快，~35 FPS）。
     * Mesa 10.3.2 在 XCloseDisplay -> destroy screen 时会对 count=0 的 barrier
     * 调 pthread_barrier_destroy（divl 0，宿主同样 SIGFPE）；用 1 个 worker 线程
     * 又会留下未 join 的 worker 与 dlclose 竞态。这里只做 GLX 正常渲染/销毁
     * 回归：cleanup1-3 后直接 _exit(0)，跳过 Mesa 的 XCloseDisplay 收尾，fd 由
     * 内核进程退出路径关闭，Xorg 侧照常回收 client。 */
    setenv("LP_NUM_THREADS", "1", 1);
    setenv("GALLIUM_DRIVER", "llvmpipe", 1);
    Display *d = NULL;
    for(int i=0;i<80 && !d;i++){ d = XOpenDisplay(":0"); if(!d) usleep(500000); }
    if(!d){ printf("[GLX] XOpenDisplay FAILED\n"); return 1; }
    int att[] = { GLX_RGBA, GLX_DOUBLEBUFFER, GLX_RED_SIZE, 5, GLX_GREEN_SIZE, 5, GLX_BLUE_SIZE, 5, GLX_DEPTH_SIZE, 16, None };
    XVisualInfo *vi = glXChooseVisual(d, DefaultScreen(d), att);
    if(!vi){ printf("[GLX] glXChooseVisual FAILED\n"); return 1; }
    GLXContext ctx = glXCreateContext(d, vi, NULL, True);
    if(!ctx){ printf("[GLX] glXCreateContext FAILED\n"); return 1; }
    Window root = RootWindow(d, vi->screen);
    Colormap cm = XCreateColormap(d, root, vi->visual, AllocNone);
    XSetWindowAttributes swa; swa.colormap = cm; swa.event_mask = ExposureMask|StructureNotifyMask;
    Window win = XCreateWindow(d, root, 0, 0, 1024, 768, 0, vi->depth, InputOutput, vi->visual, CWColormap|CWEventMask, &swa);
    XMapWindow(d, win);
    for(int i=0;i<100;i++){ while(XPending(d)){ XEvent e; XNextEvent(d,&e); } usleep(10000); }
    printf("[GLX] makecurrent...\n"); fflush(stdout);
    if(!glXMakeCurrent(d, win, ctx)){ printf("[GLX] glXMakeCurrent FAILED\n"); return 1; }
    printf("[GLX] start direct=%d\n", glXIsDirect(d, ctx)); fflush(stdout);
    printf("[GLX] vendor=%s\n", (const char*)glGetString(GL_VENDOR));
    printf("[GLX] renderer=%s\n", (const char*)glGetString(GL_RENDERER));
    printf("[GLX] version=%s\n", (const char*)glGetString(GL_VERSION));
    fflush(stdout);
    long long t0 = now_ms();
    long long tc=0, td=0, ts=0;
    int frames = 60;
    for(int i=0;i<frames;i++){
        long long a0 = now_ms();
        glViewport(0,0,1024,768);
        glClearColor((i%20)/20.0f, 0.2f, 1.0f-(i%20)/20.0f, 1.0f);
        if(i==0){ printf("[GLX] clear0\n"); fflush(stdout); }
        glClear(GL_COLOR_BUFFER_BIT|GL_DEPTH_BUFFER_BIT);
        glFinish();
        long long a1 = now_ms(); tc += a1 - a0;
        if(i==0){ printf("[GLX] clear0 done\n"); fflush(stdout); }
        glBegin(GL_TRIANGLES);
        glColor3f(1,0.3f,0.2f); glVertex2f(-0.8f,-0.6f);
        glColor3f(0.2f,1,0.3f); glVertex2f(0.8f,-0.6f);
        glColor3f(0.2f,0.4f,1); glVertex2f(0.0f,0.8f);
        glEnd();
        glFinish();
        long long a2 = now_ms(); td += a2 - a1;
        if(i==0){ printf("[GLX] draw0 done\n"); fflush(stdout); printf("[GLX] finish0 done\n"); fflush(stdout); printf("[GLX] before xsync\n"); fflush(stdout); XSync(d, False); printf("[GLX] after xsync\n"); fflush(stdout); printf("[GLX] before swap0\n"); fflush(stdout); getppid(); }
        glXSwapBuffers(d, win);
        long long a3 = now_ms(); ts += a3 - a2;
        if(i==0){ printf("[GLX] swap0 done\n"); fflush(stdout); }
        if(i % 10 == 0){ printf("[GLX] frame %d\n", i); fflush(stdout); }
    }
    long long dt = now_ms() - t0;
    printf("[GLX] %d frames in %lld ms -> %.1f fps\n", frames, dt, dt>0 ? frames*1000.0/dt : 0);
    printf("[GLX] time clear=%lld draw=%lld swap=%lld ms\n", tc, td, ts);
    fflush(stdout);
    glXMakeCurrent(d, None, NULL);
    glXDestroyContext(d, ctx);
    XDestroyWindow(d, win);
    printf("[GLX] done\n");
    fflush(stdout);
    _exit(0);   /* 跳过 Mesa 10.3.2 barrier 除零；LP=1 worker 清理竞态由 _exit 路径暴露 */
    return 0;
}
