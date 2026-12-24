/* ============================================================================
 * 赫普OS 64位 - C3 OSS /dev/dsp 音频设备
 *
 * AC97 固定 16-bit 立体声输出。应用可用 S16_LE / U8 / S8 单/双声道写入，
 * 驱动在写入路径上转换成 16-bit 立体声 PCM；DMA 使用 16 个 4KB 描述符的
 * 环形 BDL，按 CIV 回收描述符，未满时持续扩展 LVI 实现无缝播放。
 * ========================================================================== */
#include <stdint.h>
#include <stddef.h>

extern void *kmalloc(uint32_t size);
extern void kfree(void *ptr);
extern int copy_from_user(void *kdst, const void *usrc, size_t n);
extern int copy_to_user(void *udst, const void *ksrc, unsigned long n);
extern uint64_t pmm64_alloc_pages(uint64_t n);

extern int ac97_is_initialized(void);
extern int ac97_pcm_set_rate(uint32_t rate);
extern int ac97_pcm_stream_start(uint32_t bdl_phys, uint8_t lvi);
extern void ac97_pcm_stream_update_lvi(uint8_t lvi);
extern uint8_t ac97_pcm_stream_sr(void);
extern uint8_t ac97_pcm_stream_civ(void);
extern void ac97_pcm_stream_stop(void);
extern void vga_printf(const char *fmt, ...);

#define DSP_FRAGS       32
#define DSP_FRAG_BYTES  4096
#define DSP_RING_BYTES  (DSP_FRAGS * DSP_FRAG_BYTES)

#define AFMT_U8        0x08
#define AFMT_S16_LE    0x10
#define AFMT_S8        0x40

#define SNDCTL_DSP_RESET           0x5000
#define SNDCTL_DSP_SYNC            0x5001
#define SNDCTL_DSP_SPEED           0xC0045002u
#define SNDCTL_DSP_STEREO          0xC0045003u
#define SNDCTL_DSP_GETBLKSIZE      0xC0045004u
#define SNDCTL_DSP_SAMPLESIZE      0xC0045005u
#define SNDCTL_DSP_CHANNELS        0xC0045006u
#define SNDCTL_DSP_POST            0x5008
#define SNDCTL_DSP_SETFRAGMENT     0xC004500Au
#define SNDCTL_DSP_GETFMTS         0x8004500Bu
#define SNDCTL_DSP_GETOSPACE       0x8010500Cu
#define SNDCTL_DSP_GETISPACE       0x8010500Du
#define SNDCTL_DSP_NONBLOCK        0x500E
#define SNDCTL_DSP_GETCAPS         0x8004500Fu
#define SNDCTL_DSP_GETTRIG         0x80045010u
#define SNDCTL_DSP_SETTRIGGER      0x40045010u
#define SNDCTL_DSP_SETDUPLEX       0x5016
#define SNDCTL_DSP_GETODELAY       0x80045017u

typedef struct {
    uint32_t address;
    uint32_t length;
} dsp_bd_t;

static struct {
    uint8_t *ring;
    dsp_bd_t *bdl;
    uint64_t ring_phys;
    uint64_t bdl_phys;
    int allocated;
    int opened;
    int running;
    int format;
    int channels;
    int rate;
    int head_idx;
    int next_idx;
    int in_flight;
    int cur_fill;
    uint8_t stage[DSP_FRAG_BYTES];
} g_dsp;

static volatile int g_dsp_spin;

static uint64_t dsp_lock(void)
{
    uint64_t flags;
    __asm__ volatile("pushfq; pop %0; cli" : "=r"(flags) :: "memory");
    while (__atomic_exchange_n(&g_dsp_spin, 1, __ATOMIC_ACQUIRE))
        __asm__ volatile("pause");
    return flags;
}

static void dsp_unlock(uint64_t flags)
{
    __atomic_store_n(&g_dsp_spin, 0, __ATOMIC_RELEASE);
    if (flags & 0x200) __asm__ volatile("sti" ::: "memory");
}

static void dsp_hlt(void)
{
    __asm__ volatile("sti; hlt; cli" ::: "memory");
}

static int dsp_alloc_ring(void)
{
    if (g_dsp.allocated) return 0;
    uint64_t rp = pmm64_alloc_pages((DSP_RING_BYTES + 4095) / 4096);
    uint64_t bp = pmm64_alloc_pages(1);
    if (!rp || !bp) return -1;
    g_dsp.ring = (uint8_t *)(uintptr_t)rp;
    g_dsp.bdl = (dsp_bd_t *)(uintptr_t)bp;
    g_dsp.ring_phys = rp;
    g_dsp.bdl_phys = bp;
    for (int i = 0; i < DSP_FRAGS; i++) {
        g_dsp.bdl[i].address = 0;
        g_dsp.bdl[i].length = 0;
    }
    g_dsp.allocated = 1;
    return 0;
}

int dsp64_is_path(const char *path)
{
    if (!path) return 0;
    const char *want = "/dev/dsp";
    int i = 0;
    for (; want[i] || path[i]; i++)
        if (want[i] != path[i]) return 0;
    return 1;
}

/* 回收已播完的描述符：CIV 指向当前正在播放的槽位，其之前的顺序槽已完成。
 * DCH=1 表示已播到 LVI 末尾并停止，此时清空整个 in-flight 队列。 */
static void dsp_reap_locked(void)
{
    if (!g_dsp.running) return;
    uint8_t sr = ac97_pcm_stream_sr();
    if (sr & 0x01) {
        ac97_pcm_stream_stop();
        g_dsp.running = 0;
        g_dsp.in_flight = 0;
        g_dsp.head_idx = 0;
        g_dsp.next_idx = 0;
        return;
    }
    if (g_dsp.in_flight <= 0) return;
    int civ = (int)ac97_pcm_stream_civ() % DSP_FRAGS;
    int done = (civ - g_dsp.head_idx + DSP_FRAGS) % DSP_FRAGS;
    if (done <= 0) return;
    if (done >= g_dsp.in_flight) done = g_dsp.in_flight - 1;
    if (done > 0) {
        g_dsp.head_idx = (g_dsp.head_idx + done) % DSP_FRAGS;
        g_dsp.in_flight -= done;
    }
}

static void dsp_submit_locked(int idx, int bytes, int start)
{
    dsp_bd_t *bd = &g_dsp.bdl[idx];
    bd->address = (uint32_t)(g_dsp.ring_phys + (uint64_t)idx * DSP_FRAG_BYTES);
    /* AC97 BDL 低 16 位是 16-bit 采样字数（不是字节数），高两位 IOC|BUP。 */
    bd->length = ((uint32_t)bytes >> 1) | (1u << 31) | (1u << 30);
    __sync_synchronize();
    if (start) {
        ac97_pcm_stream_start((uint32_t)g_dsp.bdl_phys, (uint8_t)idx);
        g_dsp.head_idx = idx;
        g_dsp.next_idx = (idx + 1) % DSP_FRAGS;
        g_dsp.in_flight = 1;
        g_dsp.running = 1;
    } else {
        ac97_pcm_stream_update_lvi((uint8_t)idx);
        g_dsp.next_idx = (idx + 1) % DSP_FRAGS;
        g_dsp.in_flight++;
    }
}

/* 把 stage[0..bytes) 提交到 DMA；环满时阻塞等待硬件推进。 */
static int dsp_emit_wait(int bytes)
{
    if (bytes <= 0) return 0;
    if (bytes > DSP_FRAG_BYTES) bytes = DSP_FRAG_BYTES;
    for (int tries = 0; tries < 4000; tries++) {
        uint64_t f = dsp_lock();
        if (!g_dsp.running) {
            int idx = 0;
            for (int i = 0; i < bytes; i++)
                g_dsp.ring[idx * DSP_FRAG_BYTES + i] = g_dsp.stage[i];
            dsp_submit_locked(idx, bytes, 1);
            g_dsp.cur_fill = 0;
            dsp_unlock(f);
            return 0;
        }
        dsp_reap_locked();
        if (!g_dsp.running) {
            int idx = 0;
            for (int i = 0; i < bytes; i++)
                g_dsp.ring[idx * DSP_FRAG_BYTES + i] = g_dsp.stage[i];
            dsp_submit_locked(idx, bytes, 1);
            g_dsp.cur_fill = 0;
            dsp_unlock(f);
            return 0;
        }
        if (g_dsp.in_flight < DSP_FRAGS) {
            int idx = g_dsp.next_idx;
            uint8_t *dst = g_dsp.ring + (uint64_t)idx * DSP_FRAG_BYTES;
            for (int i = 0; i < bytes; i++) dst[i] = g_dsp.stage[i];
            dsp_submit_locked(idx, bytes, 0);
            g_dsp.cur_fill = 0;
            dsp_unlock(f);
            return 0;
        }
        dsp_unlock(f);
        dsp_hlt();
    }
    vga_printf("[DSP] emit timeout bytes=%d run=%d inflight=%d head=%d next=%d sr=%x civ=%x\n", bytes, g_dsp.running, g_dsp.in_flight, g_dsp.head_idx, g_dsp.next_idx, ac97_pcm_stream_sr(), ac97_pcm_stream_civ());
    return -5;
}

static int dsp_sync_wait(void)
{
    /* 先把 staging 里的半块提交出去，再等所有描述符播完。 */
    int have = 0;
    uint64_t f = dsp_lock();
    have = g_dsp.cur_fill;
    dsp_unlock(f);
    if (have > 0) {
        int rc = dsp_emit_wait(have);
        if (rc != 0) return rc;
    }
    for (int tries = 0; tries < 5000; tries++) {
        f = dsp_lock();
        dsp_reap_locked();
        int running = g_dsp.running;
        dsp_unlock(f);
        if (!running) return 0;
        dsp_hlt();
    }
    return -5;
}

int dsp64_open(const char *path)
{
    (void)path;
    if (!ac97_is_initialized()) return -19;  /* ENODEV：无 AC97 不假成功 */
    if (dsp_alloc_ring() != 0) return -12;   /* ENOMEM */
    ac97_pcm_stream_stop();
    uint64_t f = dsp_lock();
    g_dsp.opened = 1;
    g_dsp.running = 0;
    g_dsp.format = AFMT_S16_LE;
    g_dsp.channels = 2;
    g_dsp.rate = 44100;
    g_dsp.head_idx = g_dsp.next_idx = 0;
    g_dsp.in_flight = 0;
    g_dsp.cur_fill = 0;
    dsp_unlock(f);
    int r = ac97_pcm_set_rate(44100);
    if (r < 0) return r;
    return 0;
}

void dsp64_close(void)
{
    if (!g_dsp.opened) return;
    (void)dsp_sync_wait();
    ac97_pcm_stream_stop();
    uint64_t f = dsp_lock();
    g_dsp.opened = 0;
    g_dsp.running = 0;
    g_dsp.in_flight = 0;
    g_dsp.cur_fill = 0;
    dsp_unlock(f);
}

static int16_t dsp_to_s16(const uint8_t *p, int fmt)
{
    if (fmt == AFMT_U8) return (int16_t)(((int)p[0] - 128) << 8);
    if (fmt == AFMT_S8) return (int16_t)((int)(int8_t)p[0] << 8);
    return (int16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

int64_t dsp64_write(const void *ubuf, int64_t count)
{
    if (!g_dsp.opened) return -19;
    if (count <= 0) return 0;
    /* 32 位本地非主 uthread（SDL 音频线程）在环满时不能在内核里 sti;hlt
     * 等：内核态时钟 tick 不会轮转到兄弟线程，会把主线程饿死（实测 SDL
     * SDL_OpenAudio 主线程停在 CreateThread 后）。这里在不消费任何用户
     * 数据的前提下返回 -EAGAIN，由 int80 write 包装器把当前 syscall
     * 回退到 int $0x80 重入并睡眠让出，环有空位后再重新执行 write。 */
    {
        extern int uthread_local_current_nonmain(void);
        extern int uthread_has_runnable_sibling(void);
        if (g_dsp.cur_fill == 0 && uthread_local_current_nonmain() &&
            uthread_has_runnable_sibling()) {
            uint64_t f = dsp_lock();
            dsp_reap_locked();
            int full = g_dsp.running && g_dsp.in_flight >= DSP_FRAGS;
            dsp_unlock(f);
            if (full) return -11;
        }
    }
    int step = (g_dsp.format == AFMT_S16_LE) ? 2 : 1;
    if (step == 2 && (count & 1)) return -22;
    uint8_t in[256];
    int16_t out[512];
    int64_t off = 0;
    while (off < count) {
        int chunk = (int)(count - off);
        if (chunk > (int)sizeof(in)) chunk = (int)sizeof(in);
        if (step == 2 && (chunk & 1)) chunk--;
        if (copy_from_user(in, (const uint8_t *)ubuf + off, (size_t)chunk) != 0)
            return off > 0 ? off : -14;
        int ns = chunk / step;
        int outn = 0;
        int fmt = g_dsp.format;
        int ch = g_dsp.channels;
        for (int i = 0; i < ns; i++) {
            int16_t s = dsp_to_s16(in + i * step, fmt);
            out[outn++] = s;
            if (ch == 1) out[outn++] = s;  /* 单声道复制到左右声道 */
        }
        int outbytes = outn * 2;
        uint8_t *ob = (uint8_t *)out;
        int op = 0;
        while (op < outbytes) {
            uint64_t f = dsp_lock();
            int room = DSP_FRAG_BYTES - g_dsp.cur_fill;
            int take = outbytes - op;
            if (take > room) take = room;
            for (int i = 0; i < take; i++)
                g_dsp.stage[g_dsp.cur_fill + i] = ob[op + i];
            g_dsp.cur_fill += take;
            int full = (g_dsp.cur_fill == DSP_FRAG_BYTES);
            dsp_unlock(f);
            op += take;
            if (full) {
                int rc = dsp_emit_wait(DSP_FRAG_BYTES);
                if (rc != 0) return off > 0 ? off : rc;
            }
        }
        off += chunk;
    }
    return off;
}

int64_t dsp64_read(void *ubuf, int64_t count)
{
    (void)ubuf; (void)count;
    return -22;  /* 录制尚未实现，不返回假数据 */
}

int64_t dsp64_ioctl(uint64_t req, uint64_t arg)
{
    if (!g_dsp.opened) return -19;
    int v = 0;
    if (req == SNDCTL_DSP_GETFMTS) {
        v = AFMT_U8 | AFMT_S16_LE | AFMT_S8;
        if (copy_to_user((void *)arg, &v, sizeof(v)) != 0) return -14;
        return 0;
    }
    if (req == SNDCTL_DSP_GETBLKSIZE) {
        v = DSP_FRAG_BYTES;
        if (copy_to_user((void *)arg, &v, sizeof(v)) != 0) return -14;
        return 0;
    }
    if (req == SNDCTL_DSP_GETCAPS) {
        v = 0;
        if (copy_to_user((void *)arg, &v, sizeof(v)) != 0) return -14;
        return 0;
    }
    if (req == SNDCTL_DSP_GETOSPACE) {
        int info[4];
        uint64_t f = dsp_lock();
        dsp_reap_locked();
        int inf = g_dsp.in_flight;
        int fill = g_dsp.cur_fill;
        dsp_unlock(f);
        int freefrags = DSP_FRAGS - inf - (fill > 0 ? 1 : 0);
        if (freefrags < 0) freefrags = 0;
        info[0] = freefrags;
        info[1] = DSP_FRAGS;
        info[2] = DSP_FRAG_BYTES;
        info[3] = freefrags * DSP_FRAG_BYTES + (DSP_FRAG_BYTES - fill);
        if (copy_to_user((void *)arg, info, sizeof(info)) != 0) return -14;
        return 0;
    }
    if (req == SNDCTL_DSP_GETISPACE) {
        int info[4] = {0, DSP_FRAGS, DSP_FRAG_BYTES, 0};
        if (copy_to_user((void *)arg, info, sizeof(info)) != 0) return -14;
        return 0;
    }
    if (req == SNDCTL_DSP_GETODELAY) {
        uint64_t f = dsp_lock();
        dsp_reap_locked();
        v = g_dsp.in_flight * DSP_FRAG_BYTES + g_dsp.cur_fill;
        dsp_unlock(f);
        if (copy_to_user((void *)arg, &v, sizeof(v)) != 0) return -14;
        return 0;
    }
    if (req == SNDCTL_DSP_GETTRIG) {
        v = g_dsp.running ? 1 : 0;
        if (copy_to_user((void *)arg, &v, sizeof(v)) != 0) return -14;
        return 0;
    }
    if (req == SNDCTL_DSP_RESET) {
        ac97_pcm_stream_stop();
        uint64_t f = dsp_lock();
        g_dsp.running = 0;
        g_dsp.head_idx = g_dsp.next_idx = 0;
        g_dsp.in_flight = 0;
        g_dsp.cur_fill = 0;
        dsp_unlock(f);
        return 0;
    }
    if (req == SNDCTL_DSP_SYNC) return dsp_sync_wait();
    if (req == SNDCTL_DSP_POST || req == SNDCTL_DSP_NONBLOCK ||
        req == SNDCTL_DSP_SETFRAGMENT || req == SNDCTL_DSP_STEREO ||
        req == SNDCTL_DSP_SETTRIGGER || req == SNDCTL_DSP_SETDUPLEX)
        return 0;
    if (req == SNDCTL_DSP_SPEED || req == SNDCTL_DSP_CHANNELS ||
        req == SNDCTL_DSP_SAMPLESIZE) {
        if (copy_from_user(&v, (const void *)arg, sizeof(v)) != 0) return -14;
        if (req == SNDCTL_DSP_SPEED) {
            (void)dsp_sync_wait();
            int actual = ac97_pcm_set_rate((uint32_t)v);
            if (actual < 0) return -19;
            g_dsp.rate = actual;
            if (copy_to_user((void *)arg, &actual, sizeof(actual)) != 0) return -14;
            return 0;
        }
        (void)dsp_sync_wait();
        if (req == SNDCTL_DSP_CHANNELS) {
            if (v != 1 && v != 2) return -22;
            g_dsp.channels = v;
            if (copy_to_user((void *)arg, &v, sizeof(v)) != 0) return -14;
        } else {
            if (v == AFMT_U8 || v == AFMT_S8 || v == AFMT_S16_LE) {
                g_dsp.format = v;
            } else if (v == 0 || v == -1) {
                /* query: 保持当前格式 */
            } else {
                return -22;
            }
            v = g_dsp.format;
            if (copy_to_user((void *)arg, &v, sizeof(v)) != 0) return -14;
        }
        return 0;
    }
    return -25;  /* ENOTTY */
}