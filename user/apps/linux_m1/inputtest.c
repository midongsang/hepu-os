/* M2-04 探针：用 Linux evdev / mice 协议读真实键盘鼠标。
 *
 * 走 i386 裸 syscall（不依赖 glibc），验证三件事：
 *   1. /dev/input/event0 的 EVIOCGNAME / EVIOCGBIT 能答（SDL 靠它认设备）
 *   2. 键盘按键在 event0 上以 EV_KEY(code,value) 出现
 *   3. 鼠标在 event1 上有 EV_REL，且 /dev/input/mice 有 3 字节包
 *
 * 判定用阻塞读：事件由 QEMU monitor 的 sendkey / mouse_move 注入，
 * 没有真硬件也能复现。
 */
typedef unsigned int   u32;
typedef int            s32;
typedef unsigned char  u8;
typedef unsigned short u16;

struct input_event {
    u32 sec, usec;
    u16 type;
    u16 code;
    s32 value;
};

extern int  open(const char *path, int flags, ...);
extern int  read(int fd, void *buf, unsigned len);
extern int  ioctl(int fd, unsigned long req, ...);
extern int  close(int fd);
extern int  fcntl(int fd, int cmd, ...);
extern int  write(int fd, const void *buf, unsigned len);
extern void c_exit(int code);

#define F_SETFL     4
#define O_NONBLOCK  0x800

#define EV_SYN 0
#define EV_KEY 1
#define EV_REL 2

/* _IOC(_IOC_READ,'E',nr,len) = 0x80000000 | len<<16 | 'E'<<8 | nr */
#define EVIOCGVERSION 0x80044501u
#define EVIOCGID      0x80084502u
#define EVIOCGNAME(l) (0x80000000u | ((u32)(l) << 16) | 0x4506u)
#define EVIOCGBIT(e,l) (0x80000000u | ((u32)(l) << 16) | 0x4500u | (0x20u + (u32)(e)))

static int plen(const char *s) { int n = 0; while (s[n]) n++; return n; }
static void put(const char *s) { write(1, s, (unsigned)plen(s)); }
static void puthex(u32 v)
{
    char b[11];
    b[0] = '0'; b[1] = 'x';
    for (int i = 0; i < 8; i++) {
        int sh = (7 - i) * 4;
        int d = (int)((v >> sh) & 0xF);
        b[2 + i] = (char)(d < 10 ? '0' + d : 'a' + d - 10);
    }
    b[10] = 0;
    put(b);
}
static void putdec(int v)
{
    char b[12];
    int n = 0;
    unsigned u = (v < 0) ? (unsigned)(-v) : (unsigned)v;
    if (v < 0) put("-");
    if (u == 0) { put("0"); return; }
    while (u) { b[n++] = (char)('0' + (u % 10)); u /= 10; }
    while (n) { char c = b[--n]; write(1, &c, 1); }
}

static int open_dev(const char *path)
{
    int fd = open(path, 0);
    put("[IN] open ");
    put(path);
    put(fd >= 0 ? " ok fd=" : " FAIL fd=");
    putdec(fd);
    put("\n");
    return fd;
}

static void show_ident(int fd)
{
    char name[64];
    for (unsigned i = 0; i < sizeof(name); i++) name[i] = 0;
    int r = ioctl(fd, EVIOCGNAME(64), name);
    put("[IN] EVIOCGNAME rc=");
    putdec(r);
    if (r >= 0) { put(" name="); put(name); }
    put("\n");

    u8 bits[8];
    for (unsigned i = 0; i < sizeof(bits); i++) bits[i] = 0;
    r = ioctl(fd, EVIOCGBIT(0, 8), bits);
    put("[IN] EVIOCGBIT(0) rc=");
    putdec(r);
    put(" types=");
    /* 打印"这个设备有哪几类事件"：位 i 置位表示 EV_i */
    for (int i = 0; i < 8; i++) {
        for (int b = 0; b < 8; b++)
            if (bits[i] & (1u << b)) { putdec(i * 8 + b); put(" "); }
    }
    put("\n");
}

/* 开机/初始化阶段 8042 输出缓冲里的残留字节会被当成按键（实测 0x41 → KEY_F7），
 * 先非阻塞把队列抽干，才能证明后面看到的 KEY_A 是注入进来的。 */
static void drain(int fd)
{
    struct input_event ev;
    int dropped = 0;
    fcntl(fd, F_SETFL, O_NONBLOCK);
    while (dropped < 64 && read(fd, &ev, sizeof(ev)) == (int)sizeof(ev)) dropped++;
    fcntl(fd, F_SETFL, 0);
    put("[IN] drained stale=");
    putdec(dropped);
    put("\n");
}

int main(void)
{
    int fail = 0;

    int fd0 = open_dev("/dev/input/event0");
    int fd1 = open_dev("/dev/input/event1");
    int fdm = open_dev("/dev/input/mice");
    if (fd0 < 0 || fd1 < 0 || fdm < 0) {
        put("[IN] RESULT: FAIL (open)\n");
        c_exit(1);
    }
    show_ident(fd0);
    show_ident(fd1);
    drain(fd0);

    /* 1) 键盘：等到一个按下事件 */
    {
        struct input_event ev;
        int got = 0;
        for (int rounds = 0; rounds < 400 && !got; rounds++) {
            int n = read(fd0, &ev, sizeof(ev));
            if (n != (int)sizeof(ev)) continue;
            if (ev.type == EV_KEY) {
                put("[IN] KEY code=");
                putdec(ev.code);
                put(" value=");
                putdec(ev.value);
                put("\n");
                if (ev.value == 1 && ev.code == 30) got = 1;
                else if (ev.value == 1) put("[IN] (not KEY_A, ignored)\n");
            }
        }
        if (!got) { put("[IN] FAIL: no key event\n"); fail++; }
    }

    /* 2) 鼠标相对位移 */
    {
        struct input_event ev;
        int got = 0;
        for (int rounds = 0; rounds < 400 && !got; rounds++) {
            int n = read(fd1, &ev, sizeof(ev));
            if (n != (int)sizeof(ev)) continue;
            if (ev.type == EV_REL) {
                put("[IN] REL code=");
                putdec(ev.code);
                put(" value=");
                putdec(ev.value);
                put("\n");
                got = 1;
            } else if (ev.type == EV_KEY) {
                put("[IN] BTN code=");
                putdec(ev.code);
                put(" value=");
                putdec(ev.value);
                put("\n");
            }
        }
        if (!got) { put("[IN] FAIL: no rel event\n"); fail++; }
    }

    /* 3) /dev/input/mice 经典三字节包 */
    {
        u8 p[3];
        for (int i = 0; i < 3; i++) p[i] = 0;
        int n = read(fdm, p, 3);
        put("[IN] MICE n=");
        putdec(n);
        if (n == 3) {
            put(" pkt=");
            puthex(p[0]); put(" "); puthex(p[1]); put(" "); puthex(p[2]);
            if (!(p[0] & 0x08)) { put("  [bad sync bit]"); fail++; }
        } else {
            fail++;
        }
        put("\n");
    }

    put(fail ? "[IN] RESULT: FAIL\n" : "[IN] RESULT: PASS\n");
    c_exit(fail ? 1 : 0);
    return 0;
}