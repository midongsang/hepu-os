/* ============================================================================
 * Hepu OS - /dev/input/* Linux 输入设备节点（M2-04）
 *
 * 目标：让 32 位 Linux 程序（先 SDL 1.2 fbcon，再游戏）用 Linux 的 evdev /
 * PS/2 mice 协议拿到真实的键盘鼠标事件。不引入新的事件源：数据来自已有的
 * keyboard64（PS/2 扫描码）与 ps2mouse64（PS/2 鼠标包）。
 *
 * 三个节点：
 *   /dev/input/event0  键盘   struct input_event（i386 16 字节）
 *   /dev/input/event1  鼠标   struct input_event（REL_X / REL_Y / 按键 / 滚轮）
 *   /dev/input/mice    鼠标   经典 3 字节包（0x08|按键|x|y）
 *
 * 为什么不用 kernel/drivers/input.c 那个队列：它是**全局**一条队列，没有
 * 设备归属，也没有 SYN_REPORT 分组，evdev 语义要求"按设备、按报文"读。
 * 这里另起一组每设备环形缓冲，input.c 那套手势/输入法链路保持不动。
 *
 * 并发：键盘走 IRQ1、鼠标走 IRQ12，可能是不同 CPU，push 里用 spinlock
 * 关中断保护；read/ioctl 只在进程上下文，取同一把锁。
 * ========================================================================== */

#include <stdint.h>
#include "vga.h"

/* keyboard64.c 里的 inb 是 static inline，这里自己再来一份 */
static inline uint8_t indev_inb(uint16_t port)
{
    uint8_t v;
    asm volatile("inb %1, %0" : "=a"(v) : "Nd"(port));
    return v;
}

#define INDEV_KEY      0
#define INDEV_MOUSE    1
#define INDEV_COUNT    2

#define INDEV_RING     256     /* 每个设备的事件数；2 的幂，取模用 & */

/* Linux input_event（i386）：16 字节，没有 padding */
typedef struct {
    uint32_t sec;
    uint32_t usec;
    uint16_t type;
    uint16_t code;
    int32_t  value;
} indev_event_t;

#define EV_SYN   0x00
#define EV_KEY   0x01
#define EV_REL   0x02
#define EV_REP   0x14
#define SYN_REPORT 0

#define REL_X      0x00
#define REL_Y      0x01
#define REL_WHEEL  0x08
#define BTN_LEFT   0x110
#define BTN_RIGHT  0x111
#define BTN_MIDDLE 0x112

typedef struct {
    indev_event_t ev[INDEV_RING];
    uint32_t head, tail;
    int      buttons;        /* 上次上报的按键位，用来只发变化的边沿 */
    /* mice 包单独一条队列：读 /dev/input/mice 与读 event1 互不消耗 */
    uint8_t  pkt[INDEV_RING][3];
    uint32_t ph, pt;
} indev_t;

static indev_t g_dev[INDEV_COUNT];
static int g_inited;
/* C6: EVIOCGRAB 独占属主。0=未抓取；否则 = (user_slot << 16) | fd。
 * 一个物理设备（键盘或鼠标）同一时刻只有一个属主；grab 期间其它 fd 的
 * read 返回 EBUSY，新的 open 也返回 EBUSY。由 g_spin 保护。 */
static uint32_t g_grab[INDEV_COUNT];

/* 这里不 include spinlock.h：内核里 spinlock_t 的布局在共享头里，直接用
 * 现有的 spinlock_lock_irqsave 需要它的类型。用一个本地自旋字更省事，
 * 语义等价（关中断 + 原子置位）。 */
static volatile int g_spin;

static uint64_t indev_irq_save(void)
{
    uint64_t flags;
    asm volatile("pushfq; pop %0; cli" : "=r"(flags) :: "memory");
    while (__atomic_exchange_n(&g_spin, 1, __ATOMIC_ACQUIRE)) {
        asm volatile("pause");
    }
    return flags;
}

static void indev_irq_restore(uint64_t flags)
{
    __atomic_store_n(&g_spin, 0, __ATOMIC_RELEASE);
    if (flags & 0x200) asm volatile("sti" ::: "memory");
}

void inputdev64_init(void)
{
    for (int i = 0; i < INDEV_COUNT; i++) {
        g_dev[i].head = g_dev[i].tail = 0;
        g_dev[i].ph = g_dev[i].pt = 0;
        g_dev[i].buttons = 0;
        g_grab[i] = 0;
    }
    g_spin = 0;
    g_inited = 1;
    vga_puts("[INDEV] /dev/input/event0(event1) + mice ready\n");
}

/* C6: 独占查询/抓取/释放。 */
int inputdev64_open_allowed(int id)
{
    if (!g_inited || id < 0 || id >= INDEV_COUNT) return 0;
    uint64_t lk = indev_irq_save();
    int ok = (g_grab[id] == 0);
    indev_irq_restore(lk);
    return ok;
}

static int indev_grab_locked(int id, int owner)
{
    if (owner == 0) return -22;
    if (g_grab[id] && g_grab[id] != (uint32_t)owner) return -16;
    g_grab[id] = (uint32_t)owner;
    return 0;
}

void inputdev64_release_owner(int owner)
{
    if (!g_inited || owner == 0) return;
    uint64_t lk = indev_irq_save();
    for (int i = 0; i < INDEV_COUNT; i++)
        if (g_grab[i] == (uint32_t)owner) g_grab[i] = 0;
    indev_irq_restore(lk);
}

void inputdev64_release_slot(int slot)
{
    if (!g_inited || slot < 0) return;
    uint64_t lk = indev_irq_save();
    for (int i = 0; i < INDEV_COUNT; i++)
        if (g_grab[i] && (g_grab[i] >> 16) == (uint32_t)slot) g_grab[i] = 0;
    indev_irq_restore(lk);
}

/* 打开输入设备时丢掉打开之前积压的事件。
 *
 * 应用只关心「从它打开那一刻起」的输入。没有这一步，开机阶段留在环里的
 * 事件（boot menu 读键、驱动初始化时 i8042 输出缓冲里的残字节）会在程序
 * 刚进事件循环时被当成真实按键。实测：graywin 收到幽灵 KEYDOWN
 * (sym=305/288) 后立刻退出 —— 它的 case SDL_KEYDOWN 落穿到 SDL_QUIT。
 *
 * 注意 mice 包队列同理由调用方一并清掉。
 */
void inputdev64_flush_backlog(int id)
{
    if (id < 0 || id >= INDEV_COUNT) return;
    uint64_t f = indev_irq_save();
    g_dev[id].head = g_dev[id].tail;
    g_dev[id].ph   = g_dev[id].pt;
    indev_irq_restore(f);

    /* 软件环清干净还不够：8042 输出缓冲里可能还压着一个字节，等下一次
     * keyboard64_poll 把它读出来，就变成「刚打开设备就收到一个按键」。
     * 实测就是这条路把 0x61/0x41 送进了 SDL 的队列。这里一并抽干，
     * 只读键盘字节（AUX 位为 0），碰到鼠标字节就停，别抢鼠标的数据。 */
    if (id == INDEV_KEY) {
        int n = 0;
        for (int i = 0; i < 32; i++) {
            uint8_t st = indev_inb(0x64);
            if (!(st & 0x01)) break;
            if (st & 0x20) break;          /* AUX：鼠标的字节，留给鼠标 */
            (void)indev_inb(0x60);
            n++;
        }
        if (n) vga_printf("[INDEV] open: drained %d stale kbd byte(s)\n", n);
    }
}

/* 路径 → 设备号。返回 -1 表示不是输入节点。 */
int inputdev64_open_id(const char *path)
{
    if (!path) return -1;
    static const struct { const char *p; int id; } tab[] = {
        { "/dev/input/event0", INDEV_KEY },
        { "/dev/input/event1", INDEV_MOUSE },
        { "/dev/input/mice",   INDEV_MOUSE },
        { "/dev/input/mouse0", INDEV_MOUSE },
    };
    for (unsigned i = 0; i < sizeof(tab) / sizeof(tab[0]); i++) {
        const char *w = tab[i].p;
        int same = 1;
        for (int k = 0; w[k] || path[k]; k++)
            if (w[k] != path[k]) { same = 0; break; }
        if (same) return tab[i].id;
    }
    return -1;
}

/* /dev/input/mice 与 event1 共用 INDEV_MOUSE，靠路径区分读法。 */
int inputdev64_is_mice(const char *path)
{
    const char *w = "/dev/input/mice";
    if (!path) return 0;
    for (int k = 0; w[k] || path[k]; k++)
        if (w[k] != path[k]) return 0;
    return 1;
}

static void indev_stamp(indev_event_t *e)
{
    extern uint64_t rtc64_get_timestamp(void);
    extern uint64_t pit64_get_ticks(void);
    e->sec  = (uint32_t)rtc64_get_timestamp();
    e->usec = (uint32_t)((pit64_get_ticks() % 1000ULL) * 1000ULL);
}

static void indev_push_locked(int id, uint16_t type, uint16_t code, int32_t value)
{
    indev_t *d = &g_dev[id];
    uint32_t next = (d->tail + 1) & (INDEV_RING - 1);
    if (next == d->head) {
        /* 满了丢最旧 —— 输入事件宁可丢老帧，也不能把新事件挤掉 */
        d->head = (d->head + 1) & (INDEV_RING - 1);
    }
    indev_event_t *e = &d->ev[d->tail];
    indev_stamp(e);
    e->type = type;
    e->code = code;
    e->value = value;
    d->tail = next;
}

static void indev_syn_locked(int id)
{
    indev_push_locked(id, EV_SYN, SYN_REPORT, 0);
}

/* ---------------------------------------------------------------------------
 * 键盘：扫描码 set 1 → Linux KEY_*
 *
 * 只映射游戏和桌面真正用得到的键；没进表的一律不上报（宁可少一个键，
 * 也不要报错键位）。E0 前缀键单独一张表。
 * ------------------------------------------------------------------------- */
static const uint16_t sc_map[0x80] = {
    [0x01] = 1,    /* ESC */
    [0x02] = 2, [0x03] = 3, [0x04] = 4, [0x05] = 5, [0x06] = 6, [0x07] = 7,
    [0x08] = 8, [0x09] = 9, [0x0A] = 10, [0x0B] = 11,   /* 1..0 */
    [0x0C] = 12, [0x0D] = 13,                            /* - = */
    [0x0E] = 14,                                         /* backspace */
    [0x0F] = 15,                                         /* tab */
    [0x10] = 16, [0x11] = 17, [0x12] = 18, [0x13] = 19, [0x14] = 20,
    [0x15] = 21, [0x16] = 22, [0x17] = 23, [0x18] = 24, [0x19] = 25, /* q..p */
    [0x1A] = 26, [0x1B] = 27,                            /* [ ] */
    [0x1C] = 28,                                         /* enter */
    [0x1D] = 29,                                         /* left ctrl */
    [0x1E] = 30, [0x1F] = 31, [0x20] = 32, [0x21] = 33, [0x22] = 34,
    [0x23] = 35, [0x24] = 36, [0x25] = 37, [0x26] = 38,               /* a..k */
    [0x27] = 39, [0x28] = 40,                            /* ; ' */
    [0x29] = 41,                                         /* ` */
    [0x2A] = 42,                                         /* left shift */
    [0x2B] = 43,                                         /* \ */
    [0x2C] = 44, [0x2D] = 45, [0x2E] = 46, [0x2F] = 47, [0x30] = 48,
    [0x31] = 49, [0x32] = 50,                            /* z..m */
    [0x33] = 51, [0x34] = 52, [0x35] = 53,               /* , . / */
    [0x36] = 54,                                         /* right shift */
    [0x37] = 55,                                         /* kp * */
    [0x38] = 56,                                         /* left alt */
    [0x39] = 57,                                         /* space */
    [0x3A] = 58,                                         /* caps */
    [0x3B] = 59, [0x3C] = 60, [0x3D] = 61, [0x3E] = 62, [0x3F] = 63,
    [0x40] = 64, [0x41] = 65, [0x42] = 66, [0x43] = 67, [0x44] = 68, /* F1..F10 */
    [0x45] = 69, [0x46] = 70,                            /* numlock / scroll */
};

/* E0 前缀（扫描码第二字节） */
static uint16_t sc_map_e0(uint8_t sc)
{
    switch (sc) {
        case 0x48: return 103;  /* UP */
        case 0x50: return 108;  /* DOWN */
        case 0x4B: return 105;  /* LEFT */
        case 0x4D: return 106;  /* RIGHT */
        case 0x47: return 102;  /* HOME */
        case 0x4F: return 107;  /* END */
        case 0x49: return 104;  /* PGUP */
        case 0x51: return 109;  /* PGDN */
        case 0x53: return 111;  /* DELETE */
        case 0x52: return 110;  /* INSERT */
        case 0x1C: return 96;   /* KP enter */
        case 0x1D: return 97;   /* right ctrl */
        case 0x38: return 100;  /* right alt */
        default:   return 0;
    }
}

void inputdev64_key_scancode(uint8_t sc, int e0)
{
    if (!g_inited) return;
    int release = (sc & 0x80) ? 1 : 0;
    uint8_t code = sc & 0x7F;
    uint16_t key = 0;
    if (e0) {
        /* E0 0x2A / 0x36 是"假的 shift"，不用报 */
        key = sc_map_e0(code);
    } else if (code < 0x80) {
        key = sc_map[code];
    }
    if (!key) return;

    uint64_t f = indev_irq_save();
    indev_push_locked(INDEV_KEY, EV_KEY, key, release ? 0 : 1);
    indev_syn_locked(INDEV_KEY);
    indev_irq_restore(f);
}

/* ---------------------------------------------------------------------------
 * 鼠标：相对位移 + 按键边沿 + 滚轮；同时生成 /dev/input/mice 三字节包
 * dy 已由 ps2mouse64 翻成屏幕坐标（向下为正），REL_Y 直接用它。
 * ------------------------------------------------------------------------- */
void inputdev64_mouse_motion(int dx, int dy, int left, int right, int middle, int wheel)
{
    if (!g_inited) return;
    int btn = (left ? 1 : 0) | (right ? 2 : 0) | (middle ? 4 : 0);

    uint64_t f = indev_irq_save();
    indev_t *d = &g_dev[INDEV_MOUSE];

    if (dx) indev_push_locked(INDEV_MOUSE, EV_REL, REL_X, dx);
    if (dy) indev_push_locked(INDEV_MOUSE, EV_REL, REL_Y, dy);

    int changed = btn ^ d->buttons;
    if (changed & 1) indev_push_locked(INDEV_MOUSE, EV_KEY, BTN_LEFT,   (btn & 1) ? 1 : 0);
    if (changed & 2) indev_push_locked(INDEV_MOUSE, EV_KEY, BTN_RIGHT,  (btn & 2) ? 1 : 0);
    if (changed & 4) indev_push_locked(INDEV_MOUSE, EV_KEY, BTN_MIDDLE, (btn & 4) ? 1 : 0);
    d->buttons = btn;

    if (wheel) indev_push_locked(INDEV_MOUSE, EV_REL, REL_WHEEL, wheel);

    /* 有内容才收一个报文；纯空包（dx=dy=0 且无变化）不产生事件 */
    if (d->head != d->tail) indev_syn_locked(INDEV_MOUSE);

    /* mice：PS/2 三字节包，Y 轴向上为正，所以这里把 dy 反回去 */
    if (dx || dy || changed) {
        uint8_t p0 = 0x08 | (uint8_t)btn;
        int sy = -dy;
        if (dx < 0) p0 |= 0x10;
        if (sy < 0) p0 |= 0x20;
        uint32_t pn = (d->pt + 1) & (INDEV_RING - 1);
        if (pn == d->ph) d->ph = (d->ph + 1) & (INDEV_RING - 1);
        d->pkt[d->pt][0] = p0;
        d->pkt[d->pt][1] = (uint8_t)(dx & 0xFF);
        d->pkt[d->pt][2] = (uint8_t)(sy & 0xFF);
        d->pt = pn;
    }
    indev_irq_restore(f);
}

int inputdev64_has_data(int id, int mice)
{
    if (!g_inited || id < 0 || id >= INDEV_COUNT) return 0;
    uint64_t f = indev_irq_save();
    int has = mice ? (g_dev[id].ph != g_dev[id].pt)
                   : (g_dev[id].head != g_dev[id].tail);
    indev_irq_restore(f);
    return has;
}

/* 读事件。nonblock=1 时没有数据返回 0；否则阻塞到至少一个事件。
 * 返回值是字节数，保证只返回完整事件/完整包。 */

/* 设备侧泵：shell 阶段没人调 mouse64_update / 键盘 IRQ1 也可能被 8042 吞掉，
 * 所以读设备时自己把硬件字节取一遍。必须在 indev 锁外调用 —— 钩子内部会拿
 * indev 锁，反过来这里拿 keyboard64 的 g_kbd_lock，锁序保持 kbd -> indev。 */
typedef struct { int dx, dy, wheel; uint8_t left, right, middle, valid; } indev_ps2_ev_t;
extern void keyboard64_poll(void);
extern int  ps2mouse_poll(indev_ps2_ev_t *ev);

static void inputdev64_pump(int id)
{
    if (id == INDEV_KEY) {
        keyboard64_poll();
    } else {
        indev_ps2_ev_t ev;
        for (int i = 0; i < 8; i++) {
            if (!ps2mouse_poll(&ev)) break;
        }
    }
}

/* select/poll 用：这个设备还剩多少"完整可交付"的数据。
 * 事件设备按条数判断（半条不算），mice 按 3 字节包判断。 */
int inputdev64_pending(int id, int mice)
{
    if (!g_inited || id < 0 || id >= INDEV_COUNT) return 0;
    uint64_t f = indev_irq_save();
    indev_t *d = &g_dev[id];
    int n;
    if (mice) n = (d->pt - d->ph + INDEV_RING) & (INDEV_RING - 1);
    else      n = (d->tail - d->head + INDEV_RING) & (INDEV_RING - 1);
    indev_irq_restore(f);
    return n;
}

int inputdev64_read(int id, int owner, char *ubuf, int count, int nonblock, int mice)
{
    if (!g_inited || id < 0 || id >= INDEV_COUNT) return -1;
    {
        uint64_t lk = indev_irq_save();
        int denied = (g_grab[id] && g_grab[id] != (uint32_t)owner);
        indev_irq_restore(lk);
        if (denied) return -16;   /* EBUSY：已被另一 fd 独占 */
    }
    extern int copy_to_user(void *dst, const void *src, unsigned long n);

    uint8_t tmp[INDEV_RING * 24];
    int n = 0;
    /* Linux input_event：x86_64 是 24 字节（64 位 timeval），i386 是 16 字节。
     * Xorg 是 amd64 进程，按 24 字节解析；给 16 字节会被 libevdev 判 EINVAL。 */
    extern int user_process_current_env_type(void);
    int wide = (user_process_current_env_type() != 2 /* ENV_LINUX32 */);

    for (;;) {
        { extern void uthread_remote_cancel_point(void);
          uthread_remote_cancel_point(); }
        inputdev64_pump(id);

        uint64_t f = indev_irq_save();
        indev_t *d = &g_dev[id];
        if (mice) {
            n = 0;
            while (n + 3 <= count && d->ph != d->pt) {
                tmp[n++] = d->pkt[d->ph][0];
                tmp[n++] = d->pkt[d->ph][1];
                tmp[n++] = d->pkt[d->ph][2];
                d->ph = (d->ph + 1) & (INDEV_RING - 1);
            }
        } else {
            n = 0;
            int esz = wide ? 24 : 16;
            while (n + esz <= count && d->head != d->tail) {
                indev_event_t *e = &d->ev[d->head];
                if (wide) {
                    uint8_t *q = tmp + n;
                    for (int i = 0; i < 24; i++) q[i] = 0;
                    uint64_t sec = e->sec, usec = e->usec;
                    __builtin_memcpy(q, &sec, 8);
                    __builtin_memcpy(q + 8, &usec, 8);
                    __builtin_memcpy(q + 16, &e->type, 2);
                    __builtin_memcpy(q + 18, &e->code, 2);
                    __builtin_memcpy(q + 20, &e->value, 4);
                    n += 24;
                } else {
                    __builtin_memcpy(tmp + n, e, sizeof(*e));
                    n += (int)sizeof(*e);
                }
                d->head = (d->head + 1) & (INDEV_RING - 1);
            }
        }
        indev_irq_restore(f);

        if (n > 0) break;
        /* Linux evdev：O_NONBLOCK 下无数据是 -EAGAIN，不是 0（0 是 EOF）。
         * Xorg libevdev 把 0 当成异常，会刷 "Read error: Invalid argument"。 */
        if (nonblock) return -11;

        /* 阻塞：开中断等下一次 IRQ。syscall 入口是 cli，直接 hlt 会睡死。 */
        asm volatile("sti; hlt; cli" ::: "memory");
    }

    if (copy_to_user(ubuf, tmp, (unsigned long)n) != 0) return -1;
    return n;
}

/* ---------------------------------------------------------------------------
 * ioctl：只实现 SDL 1.2 探测设备时会用到的那几个 EVIOCG*。
 * 编号按 linux/input.h 的 _IOC 编码解，不写死具体常量。
 * ------------------------------------------------------------------------- */
#define IND_GET_NAME   0x06
#define IND_GET_PHYS   0x07
#define IND_GET_UNIQ   0x08
#define IND_GET_ID     0x02
#define IND_GET_VERSION 0x01
#define IND_GET_KEY    0x18
#define IND_GET_BIT    0x20
#define IND_GRAB       0x90
#define IND_GET_REP    0x03
#define IND_GET_PROP   0x09
#define IND_GET_LED    0x19
#define IND_GET_SW     0x1B

int inputdev64_ioctl(int id, int owner, unsigned long req, unsigned long arg)
{
    extern int copy_to_user(void *dst, const void *src, unsigned long n);
    if (!g_inited || id < 0 || id >= INDEV_COUNT) return -22;

    unsigned type = (unsigned)((req >> 8) & 0xFF);
    if (type != 'E') return -25;   /* ENOTTY */
    unsigned nr   = (unsigned)(req & 0xFF);
    unsigned size = (unsigned)((req >> 16) & 0x3FFF);

    if (nr == IND_GET_VERSION) {
        int v = 0x010001;
        return copy_to_user((void *)arg, &v, sizeof(v)) == 0 ? 0 : -14;
    }
    if (nr == IND_GET_ID) {
        struct { uint16_t bustype, vendor, product, version; } iid;
        iid.bustype = 0x11;                      /* BUS_I8042 */
        iid.vendor  = id == INDEV_KEY ? 0x0001 : 0x0002;
        iid.product = 0x0001;
        iid.version = 0x0100;
        return copy_to_user((void *)arg, &iid, sizeof(iid)) == 0 ? 0 : -14;
    }
    if (nr == IND_GET_NAME || nr == IND_GET_PHYS || nr == IND_GET_UNIQ) {
        const char *s = "";
        if (nr == IND_GET_NAME) s = id == INDEV_KEY ? "PS/2 Keyboard" : "PS/2 Mouse";
        else if (nr == IND_GET_PHYS) s = id == INDEV_KEY ? "isa0060/serio0/input0"
                                                        : "isa0060/serio1/input0";
        unsigned len = 0;
        while (s[len]) len++;
        len++;                                    /* 含结尾 NUL */
        if (len > size) len = size;
        if (!len) return 0;
        return copy_to_user((void *)arg, s, len) == 0 ? 0 : -14;
    }
    if (nr >= IND_GET_BIT && nr <= IND_GET_BIT + 0x1F) {
        unsigned ev = nr - IND_GET_BIT;
        /* M2-07: KEY 位图要覆盖到 KEY_MAX=0x2ff（BTN_LEFT=0x110 起），
         * libevdev 的 key_bits 就是 KEY_CNT/8=96 字节；原来 8 字节会在
         * 鼠标 BTN_LEFT..BTN_MIDDLE 写入时踩坏内核栈。 */
        uint8_t bits[96];
        for (unsigned i = 0; i < sizeof(bits); i++) bits[i] = 0;
        if (ev == 0) {
            bits[EV_SYN / 8] |= 1u << (EV_SYN % 8);
            bits[EV_KEY / 8] |= 1u << (EV_KEY % 8);
            if (id == INDEV_KEY) bits[EV_REP / 8] |= 1u << (EV_REP % 8);
            else                 bits[EV_REL / 8] |= 1u << (EV_REL % 8);
        } else if (ev == EV_KEY) {
            if (id == INDEV_KEY) {
                for (int k = 1; k <= 58; k++) bits[k / 8] |= 1u << (k % 8);
                for (int k = 59; k <= 70; k++) bits[k / 8] |= 1u << (k % 8);
                for (int k = 96; k <= 111; k++) bits[k / 8] |= 1u << (k % 8);
            } else {
                for (int k = BTN_LEFT; k <= BTN_MIDDLE; k++)
                    bits[k / 8] |= 1u << (k % 8);
            }
        } else if (ev == EV_REL && id == INDEV_MOUSE) {
            bits[REL_X / 8] |= 1u << (REL_X % 8);
            bits[REL_Y / 8] |= 1u << (REL_Y % 8);
            bits[REL_WHEEL / 8] |= 1u << (REL_WHEEL % 8);
        }
        unsigned n = size < sizeof(bits) ? size : (unsigned)sizeof(bits);
        return copy_to_user((void *)arg, bits, n) == 0 ? 0 : -14;
    }
    if (nr == IND_GET_KEY) {
        uint8_t keys[16];
        for (unsigned i = 0; i < sizeof(keys); i++) keys[i] = 0;
        unsigned n = size < sizeof(keys) ? size : (unsigned)sizeof(keys);
        return copy_to_user((void *)arg, keys, n) == 0 ? 0 : -14;
    }
    /* M2-07: libevdev_set_fd（xf86-input-evdev 依赖）会逐个查询这些，
     * 少一个就返回 ENOTTY → "Unable to query fd"。按真实设备给合理值。 */
    if (nr == IND_GET_PROP) {
        uint8_t props[8];
        for (unsigned i = 0; i < sizeof(props); i++) props[i] = 0;
        unsigned n = size < sizeof(props) ? size : (unsigned)sizeof(props);
        return copy_to_user((void *)arg, props, n) == 0 ? 0 : -14;
    }
    if (nr == IND_GET_LED || nr == IND_GET_SW) {
        uint8_t v[16];
        for (unsigned i = 0; i < sizeof(v); i++) v[i] = 0;
        unsigned n = size < sizeof(v) ? size : (unsigned)sizeof(v);
        return copy_to_user((void *)arg, v, n) == 0 ? 0 : -14;
    }
    if (nr == IND_GET_REP) {
        int rep[2] = { 250, 33 };
        unsigned n = size < sizeof(rep) ? size : (unsigned)sizeof(rep);
        return copy_to_user((void *)arg, rep, n) == 0 ? 0 : -14;
    }
    if (nr == IND_GRAB) {
        /* C6: 真独占。arg!=0 抓取；arg==0 释放。已由其它 fd 抓取返回 EBUSY。 */
        uint64_t lk = indev_irq_save();
        int rc;
        if (arg) rc = indev_grab_locked(id, owner);
        else {
            if (g_grab[id] == (uint32_t)owner) g_grab[id] = 0;
            rc = 0;
        }
        indev_irq_restore(lk);
        return rc;
    }
    return -25;
}