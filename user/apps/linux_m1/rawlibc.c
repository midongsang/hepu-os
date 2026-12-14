/* M2-02：给 SDL 1.2 静态库用的极简 libc。
 * 不链接 glibc —— Hepu 的 i386 TLS/vDSO 还没补齐，glibc 的
 * __libc_do_syscall 会走 %gs:0x10 的 vsyscall 指针。这里所有
 * 系统调用都走 fb32_sys.S 的裸 int 0x80，内存用静态 bump 堆。
 */
typedef unsigned int u32;
typedef unsigned long size_t;

extern int c_open(const char *path);
extern int c_read(int fd, void *buf, unsigned len);
extern int c_close(int fd);
extern int c_fcntl(int fd, int cmd, int arg);
extern int c_ioctl(int fd, unsigned req, void *arg);
extern int c_write(int fd, const void *buf, unsigned len);
extern void *c_mmap2(void *addr, u32 len, int prot, int flags, int fd, u32 pgoff);
extern void c_exit(int code);

int open(const char *p, int flags, ...) { (void)flags; return c_open(p); }
int close(int fd) { return c_close(fd); }
int fcntl(int fd, int cmd, ...) {
    __builtin_va_list ap;
    __builtin_va_start(ap, cmd);
    int a = __builtin_va_arg(ap, int);
    __builtin_va_end(ap);
    return c_fcntl(fd, cmd, a);
}
int ioctl(int fd, unsigned long req, ...) {
    /* 只支持 SDL fbcon 真正用到的调用；参数从寄存器拿不到可变参数，
     * 用 __builtin_va_arg 取第三个参数。 */
    __builtin_va_list ap;
    __builtin_va_start(ap, req);
    void *arg = __builtin_va_arg(ap, void *);
    __builtin_va_end(ap);
    return c_ioctl(fd, (unsigned)req, arg);
}
int write(int fd, const void *buf, unsigned len) { return c_write(fd, buf, len); }
int read(int fd, void *buf, unsigned len) { return c_read(fd, buf, len); }
void *mmap(void *addr, size_t len, int prot, int flags, int fd, long off) {
    return c_mmap2(addr, (u32)len, prot, flags, fd, (u32)(off >> 12));
}
int munmap(void *addr, size_t len) { (void)addr; (void)len; return 0; }
int access(const char *p, int m) { (void)m; return c_open(p) < 0 ? -1 : 0; }
int getpagesize(void) { return 4096; }
int geteuid(void) { return 0; }
extern int c_nanosleep(const void *req, void *rem);
extern int c_clock_gettime(int clk, void *ts);
int clock_gettime(int clk, void *ts) { return c_clock_gettime(clk, ts); }
int nanosleep(const void *req, void *rem) { return c_nanosleep(req, rem); }
int usleep(unsigned usec) {
    struct { int sec, nsec; } ts;
    ts.sec = (int)(usec / 1000000u);
    ts.nsec = (int)((usec % 1000000u) * 1000u);
    return c_nanosleep(&ts, 0);
}
int gettimeofday(void *tv, void *tz) { (void)tz; if (tv) { ((u32*)tv)[0]=0; ((u32*)tv)[1]=0; } return 0; }
char *getenv(const char *name) {
    /* M2-04b：/dev/input/mice 已经通了，fbcon 的鼠标不再需要 NOMO 绕法。
     * 这里只保留一个空表：SDL 用 SDL_getenv 读 SDL_VIDEODRIVER 等配置。 */
    (void)name;
    return 0;
}
int setenv(const char *n, const char *v, int o) { (void)n; (void)v; (void)o; return 0; }
int *__errno_location(void) { static int e; return &e; }

/* ---- 静态 bump 堆 ---- */
#define HEAP_SIZE (12u * 1024 * 1024)
static char g_heap[HEAP_SIZE];
static u32 g_heap_used;

void *malloc(size_t n) {
    u32 a = (g_heap_used + 15u) & ~15u;
    if (a + n > HEAP_SIZE) return 0;
    g_heap_used = a + (u32)n;
    return g_heap + a;
}
void free(void *p) { (void)p; }
void *calloc(size_t n, size_t s) {
    void *p = malloc(n * s);
    if (p) { char *q = p; for (size_t i = 0; i < n * s; i++) q[i] = 0; }
    return p;
}
void *realloc(void *p, size_t n) {
    void *q = malloc(n);
    if (p && q) { char *a = p, *b = q; for (size_t i = 0; i < n; i++) b[i] = a[i]; }
    return q;
}

/* ---- 字符串/内存 ---- */
void *memcpy(void *d, const void *s, size_t n) { char *a=d; const char *b=s; for (size_t i=0;i<n;i++) a[i]=b[i]; return d; }
void *memmove(void *d, const void *s, size_t n) {
    char *a=d; const char *b=s;
    if (a < b) { for (size_t i=0;i<n;i++) a[i]=b[i]; }
    else { for (size_t i=n;i>0;i--) a[i-1]=b[i-1]; }
    return d;
}
void *memset(void *d, int c, size_t n) { char *a=d; for (size_t i=0;i<n;i++) a[i]=(char)c; return d; }
int memcmp(const void *a, const void *b, size_t n) {
    const char *x=a,*y=b; for (size_t i=0;i<n;i++) { if (x[i]!=y[i]) return x[i]-y[i]; } return 0;
}
size_t strlen(const char *s) { size_t n=0; while (s[n]) n++; return n; }
int strcmp(const char *a, const char *b) { while (*a && *a==*b) { a++; b++; } return *a-*b; }
int strcasecmp(const char *a, const char *b) {
    while (*a && *b) {
        char x=*a, y=*b;
        if (x>='A'&&x<='Z') x+=32; if (y>='A'&&y<='Z') y+=32;
        if (x!=y) return x-y;
        a++; b++;
    }
    return *a-*b;
}
char *strcpy(char *d, const char *s) { char *r=d; while ((*d++=*s++)); return r; }
char *strncpy(char *d, const char *s, size_t n) { size_t i=0; for (;i<n&&s[i];i++) d[i]=s[i]; for (;i<n;i++) d[i]=0; return d; }
char *strchr(const char *s, int c) { while (*s) { if (*s==(char)c) return (char*)s; s++; } return 0; }
char *strrchr(const char *s, int c) { const char *r=0; while (*s) { if (*s==(char)c) r=s; s++; } return (char*)r; }
int atoi(const char *s) { int v=0, neg=0; if (*s=='-') { neg=1; s++; } while (*s>='0'&&*s<='9') { v=v*10+(*s-'0'); s++; } return neg?-v:v; }

/* ---- stdio：SDL 只用来读 /etc/fb.modes，Hepu 没有就返回空 ---- */
void *fopen(const char *p, const char *m) { (void)p; (void)m; return 0; }
int fclose(void *f) { (void)f; return 0; }
char *fgets(char *s, int n, void *f) { (void)f; if (n>0) s[0]=0; return 0; }
int ferror(void *f) { (void)f; return 0; }
int fseek(void *f, long o, int w) { (void)f; (void)o; (void)w; return -1; }
long ftell(void *f) { (void)f; return -1; }
size_t fread(void *d, size_t n, size_t c, void *f) { (void)d;(void)n;(void)c;(void)f; return 0; }
size_t fwrite(const void *d, size_t n, size_t c, void *f) { (void)d;(void)n;(void)c;(void)f; return 0; }
int __isoc99_sscanf(const char *s, const char *f, ...) { (void)s;(void)f; return 0; }
int __isoc99_fscanf(void *f, const char *s, ...) { (void)f;(void)s; return 0; }

/* ---- 线程/动态加载/iconv：M2-02 只需要单线程 fbcon ---- */
int pthread_create(void *a, void *b, void *c, void *d) { (void)a;(void)b;(void)c;(void)d; return -1; }
int pthread_join(void *a, void *b) { (void)a;(void)b; return 0; }
int pthread_detach(void *a) { (void)a; return 0; }
int pthread_cancel(void *a) { (void)a; return 0; }
int pthread_mutex_init(void *a, void *b) { (void)a;(void)b; return 0; }
int pthread_mutex_destroy(void *a) { (void)a; return 0; }
int pthread_mutex_lock(void *a) { (void)a; return 0; }
int pthread_mutex_unlock(void *a) { (void)a; return 0; }
int pthread_cond_init(void *a, void *b) { (void)a;(void)b; return 0; }
int pthread_cond_destroy(void *a) { (void)a; return 0; }
int pthread_cond_wait(void *a, void *b) { (void)a;(void)b; return 0; }
int pthread_cond_timedwait(void *a, void *b, void *c) { (void)a;(void)b;(void)c; return 0; }
int pthread_cond_signal(void *a) { (void)a; return 0; }
int pthread_cond_broadcast(void *a) { (void)a; return 0; }
int pthread_attr_init(void *a) { (void)a; return 0; }
int pthread_attr_setdetachstate(void *a, int b) { (void)a;(void)b; return 0; }
void *dlopen(const char *p, int f) { (void)p;(void)f; return 0; }
void *dlsym(void *h, const char *s) { (void)h;(void)s; return 0; }
int dlclose(void *h) { (void)h; return 0; }
char *dlerror(void) { return "no dlopen"; }
void *iconv_open(const char *t, const char *f) { (void)t;(void)f; return 0; }
int iconv_close(void *h) { (void)h; return 0; }
int iconv(void *h, char **in, size_t *inl, char **out, size_t *outl) { (void)h;(void)in;(void)inl;(void)out;(void)outl; return -1; }

/* ---- 数学：fbcon 的缩放 YUV 才用，M2-02 不走 ---- */
double log(double x) { (void)x; return 0.0; }
double pow(double x, double y) { (void)x;(void)y; return 0.0; }

/* ---- ctype：SDL 解析模式时用 isdigit ---- */
static unsigned short g_ctype[256];
static int g_tolower[256], g_toupper[256];
static int g_ctype_inited;
static void ctype_init(void) {
    if (g_ctype_inited) return;
    g_ctype_inited = 1;
    for (int i = 0; i < 256; i++) {
        g_tolower[i] = i; g_toupper[i] = i;
        unsigned short f = 0;
        if (i >= '0' && i <= '9') f = 0x800;
        else if ((i|32) >= 'a' && (i|32) <= 'z') f = 0x400;
        if (i >= 'A' && i <= 'Z') g_tolower[i] = i + 32;
        if (i >= 'a' && i <= 'z') g_toupper[i] = i - 32;
        if (i == ' ' || (i >= 9 && i <= 13)) f |= 0x2000;
        g_ctype[i] = f;
    }
}
unsigned short **__ctype_b_loc(void) { ctype_init(); static unsigned short *p = g_ctype; return &p; }
int **__ctype_tolower_loc(void) { ctype_init(); static int *p = g_tolower; return &p; }
int **__ctype_toupper_loc(void) { ctype_init(); static int *p = g_toupper; return &p; }

/* ---- 其他 ---- */
int ioperm(unsigned long a, unsigned long n, int b) { (void)a;(void)n;(void)b; return 0; }
void __stack_chk_fail(void) { c_exit(127); }

/* ---- SDL fbcon 解析模式表时的目录/排序/终端查询 ---- */
void *opendir(const char *p) { (void)p; return 0; }
int closedir(void *d) { (void)d; return 0; }
void *readdir(void *d) { (void)d; return 0; }
int dup(int fd) { (void)fd; return -1; }
int __fdelt_chk(int fd) { (void)fd; return 0; }
extern int c_select(int nfds, void *r, void *w, void *e, void *t);
int select(int n, void *r, void *w, void *e, void *t) { return c_select(n, r, w, e, t); }
int tcgetattr(int fd, void *t) { (void)fd; if (t) { char *p=t; for(int i=0;i<64;i++) p[i]=0; } return 0; }
int tcsetattr(int fd, int a, const void *t) { (void)fd;(void)a;(void)t; return 0; }
int signal(int s, void *h) { (void)s;(void)h; return 0; }
int sigaction(int s, const void *a, void *o) { (void)s;(void)a;(void)o; return 0; }
int raise(int s) { (void)s; return 0; }
char *strdup(const char *s) { char *p = malloc(strlen(s)+1); if (p) strcpy(p,s); return p; }
char *strstr(const char *h, const char *n) {
    while (*h) { const char *a=h, *b=n; while (*b && *a==*b) { a++; b++; } if (!*b) return (char*)h; h++; }
    return 0;
}
long strtol(const char *s, char **e, int base) { (void)e;(void)base; return atoi(s); }
double strtod(const char *s, char **e) { (void)e; return (double)atoi(s); }
void qsort(void *base, size_t n, size_t w, int (*cmp)(const void*, const void*)) {
    char *b = base;
    for (size_t i=1;i<n;i++) for (size_t j=i;j>0;j--) {
        char *x=b+(j-1)*w, *y=b+j*w;
        if (cmp(x,y) <= 0) break;
        for (size_t k=0;k<w;k++) { char t=x[k]; x[k]=y[k]; y[k]=t; }
    }
}
int __snprintf_chk(char *buf, size_t n, int flag, size_t sl, const char *fmt, ...) {
    (void)flag;(void)sl;
    /* 只够 SDL 拼错误串：原样拷贝格式串，不做 % 展开。 */
    size_t i=0; while (fmt[i] && i+1<n) { buf[i]=fmt[i]; i++; }
    if (n) buf[i]=0;
    return (int)i;
}
