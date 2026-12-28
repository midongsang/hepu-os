/* ============================================================================
 * 赫普OS - 64位图形子系统（简化版）
 * 支持VBE线性帧缓冲，基本绘图和字体渲染
 * V0.10.6: 初始实现
 * V0.10.95: P3-1图形共享实现，引用shared/gfx/gfx_shared.h
 * V0.13.1: 矢量图元扩展（直线/圆/弧/椭圆/多边形/贝塞尔/抗锯齿/alpha混合）
 * ========================================================================== */

#include <stdint.h>
#include "display_backend.h"
#include "spinlock.h"
#include <stddef.h>
#include "../../shared/gfx/gfx_shared.h"
#include "math64.h"
#include "vg64.h"   /* P19.2: 图元统一到矢量管线 */
#include "cjk16.h"  /* M0: TTF 缺字时的 16x16 点阵兜底 */

int gfx64_init(void);

/* V0.55.1: 以下两个函数在文件内先被调用、后定义, 在此提前原型以消除隐式声明 */
void gfx64_blit_background(uint8_t *bg, int x, int y, int w, int h);
void gfx64_blit_to(uint8_t *dstfb, uint8_t *bg, int x, int y, int w, int h);
void gfx64_blend_pixel(int x, int y, uint32_t fg, int alpha);
/* present 在文件内先被初始化流程调用、后定义, 前置原型消除隐式声明 */
void gfx64_present(void);

/* 图形模式信息（使用共享gfx_framebuffer_t结构） */
static gfx_framebuffer_t gfx_fb_info = {0};

/* KERNEL_SCOPE §5-4: framebuffer 契约描述。phys 是**物理**基址 —— gfx_fb_info
 * 里的 framebuffer 是内核映射后的虚拟地址，交出去对用户态没意义。 */
static uint64_t g_fb_phys = 0;
/* 内核页表里已经覆盖的 LFB 字节数（从 g_fb_phys 起算）。切到更大的模式时
 * 必须把新增的显存页补进页表，否则写到旧 3MB 边界外就是 PTE=0 缺页。 */
static uint64_t g_lfb_map_bytes = 0;
static fb_desc_t g_fb_desc = {0};

/* 兼容旧代码的宏（逐步迁移到gfx_fb_info） */
#define gfx_width       (gfx_fb_info.width)
#define gfx_height      (gfx_fb_info.height)
#define gfx_pitch       (gfx_fb_info.pitch)
#define gfx_bpp         (gfx_fb_info.bpp)
#define gfx_fb          ((uint8_t*)gfx_fb_info.framebuffer)
#define gfx_initialized (gfx_fb_info.initialized)

/* P9: 双缓冲 — 后台缓冲运行时 pmm 动态分配 (避免 3MB 静态 BSS 未映射崩溃)
 * P4-A: 改为按当前模式精确分配并在模式切换时回收旧缓冲。旧缓冲不立即释放:
 * 绘制路径在无锁状态读取 gfx_target, 先放进退休表, 至少经过
 * GFX_BB_GRACE_TICKS (1s) 且有后续 present 时才释放, 避免跨核在途绘制 UAF。 */
#define GFX_BB_GRACE_TICKS 1000ULL
#define GFX_BB_RETIRED_MAX 4
struct gfx_bb_retired {
    uint64_t phys;
    uint64_t pages;
    uint64_t since;
};
static struct gfx_bb_retired bb_retired[GFX_BB_RETIRED_MAX];
static uint8_t *back_buffer = 0;
static uint64_t back_buf_bytes = 0;
static uint64_t back_buf_pages = 0;
static int back_buf_alloc_ok = 0;
static uint8_t *front_buffer = (uint8_t *)0;
static uint8_t *gfx_target = (uint8_t *)0;   /* 当前渲染目标（默认=帧缓冲） */

/* 引导器在 0x6010 放了这个 magic, 表示"屏幕上已经有一块画好的启动/加载界面,
 * 内核接管后不要清屏、也不要把启动日志画到帧缓冲上 —— 让它一路留到桌面第一帧
 * 覆盖"。没有这个 magic(传统 GRUB/stage2 路径)就保持原来的行为: 清成深蓝 +
 * 打初始化标题 + 把内核日志镜像到 fb。 */
#define HEPU_HOLD_SCREEN_MAGIC 0x484C4459u   /* "HLDY" */
static int g_hold_bootscreen = 0;

/* V0.59.13 分段计时: rdtsc 取周期数, 只用于定位瓶颈, 不影响渲染逻辑 */
static inline uint64_t gfx_rdtsc(void)
{
    uint32_t a, d;
    __asm__ volatile("rdtsc" : "=a"(a), "=d"(d));
    return ((uint64_t)d << 32) | a;
}
uint64_t gfx64_prof_present;      /* present + present_region 累计 cycles */

/* 裁剪矩形(V0.59.8): 屏幕坐标, 左闭右开。g_clip_on=0 表示不裁。
 * 只作用在四个叶子函数(put_pixel/get_pixel/fill_rect/blend_pixel)上 ——
 * 圆角、线、圆、TTF 文字最终都落到这几个入口, 所以上层不必各自处理。
 * 这是"渲染原语统一"的第一步: 裁剪有了统一来源, 后面接 Surface 才有地方挂。 */
static int g_clip_on = 0;
static int g_clip_x0 = 0, g_clip_y0 = 0, g_clip_x1 = 0, g_clip_y1 = 0;

void gfx64_clip_set(int x, int y, int w, int h)
{
    g_clip_x0 = x + (w > 0 ? 0 : 0);
    g_clip_y0 = y;
    g_clip_x1 = x + (w > 0 ? w : 0);
    g_clip_y1 = y + (h > 0 ? h : 0);
    g_clip_on = 1;
}

void gfx64_clip_disable(void) { g_clip_on = 0; }

/* 渲染目标上下文(V0.59.11): 允许把绘制落到调用方缓冲(窗口 surface)上。
 * 三个概念分开:
 *   target   —— 画到哪块内存(默认 gfx_target/front, 有了 rt 就是 rt 缓冲)
 *   origin   —— 坐标系平移: 上层仍用屏幕坐标, 写入时减 (ox,oy) 落进缓冲
 *   pitch    —— rt 缓冲的行跨度 = 自身宽度(与屏幕 pitch 不同, 必须单独取)
 * clip 保持屏幕坐标语义, 所以在四个叶子函数里先裁再平移。
 * 只在 put_pixel/get_pixel/fill_rect/blend_pixel 上生效 —— 窗口内容全部经由它们。 */
static uint8_t *g_rt_buf = 0;
static int g_rt_w = 0, g_rt_h = 0;
static int g_rt_ox = 0, g_rt_oy = 0;

void gfx64_target_begin(void *buf, int w, int h, int ox, int oy)
{
    g_rt_buf = (uint8_t *)buf;
    g_rt_w = w;
    g_rt_h = h;
    g_rt_ox = ox;
    g_rt_oy = oy;
}

void gfx64_target_end(void)
{
    g_rt_buf = 0;
    g_rt_ox = g_rt_oy = 0;
}

int gfx64_in_surface(void) { return g_rt_buf != 0; }
void *gfx64_surface_buffer(void) { return g_rt_buf; }
int gfx64_surface_pitch(void) { return g_rt_w; }
int gfx64_surface_height(void) { return g_rt_h; }
int gfx64_surface_origin_x(void) { return g_rt_ox; }
int gfx64_surface_origin_y(void) { return g_rt_oy; }

static __attribute__((unused)) uint8_t *gfx64_cur_buf(void)
{
    if (g_rt_buf) return g_rt_buf;
    return gfx_target ? gfx_target : front_buffer;
}

/* 渲染目标格式(V0.69 P1):
 *   前台 = 引导器/固件给的**扫描输出格式**(可能是 16/24/32bpp);
 *   后台缓冲、窗口 surface、静态层背景 = 合成层的**32bpp XRGB8888**。
 * 这两件事过去都被 gfx_bpp/gfx_pitch 一个全局变量代替, 所以 16bpp 屏下
 * 桌面会拿 16bpp 的 pitch 往 32bpp 的后台缓冲写。这里把"当前目标"的格式
 * 单独判出来, 所有叶子原语只认目标, 不再直接认屏幕。
 *
 * gfx_target 非前台时, 现有调用方只有后台缓冲和 OOBE 传入的后台缓冲,
 * 都是 width*4 紧排的 32bpp; 若将来接 24bpp 离屏 RT, 应改为显式目标描述。 */
static int gfx64_target_is_front(void)
{
    return (!gfx_target || gfx_target == front_buffer);
}
static int gfx64_target_bpp(void)
{
    if (g_rt_buf) return 32;
    if (!gfx64_target_is_front()) return 32;
    return gfx_bpp;
}
static int gfx64_target_pitch_bytes(void)
{
    if (g_rt_buf) return g_rt_w * 4;
    if (!gfx64_target_is_front()) return (int)gfx_width * 4;
    return (int)gfx_pitch;
}
static int gfx64_cur_pitch32(void)
{
    if (g_rt_buf) return g_rt_w;
    return gfx64_target_pitch_bytes() / 4;
}

/* 32bpp XRGB8888 -> 扫描输出像素。16bpp 用标准 RGB565:
 * d[15:11]=R, d[10:5]=G, d[4:0]=B; 24bpp 按字节 B,G,R 存放。 */
static uint16_t gfx64_pack_rgb565(uint32_t c)
{
    uint16_t r = (uint16_t)((c >> 16) & 0xFF);
    uint16_t g = (uint16_t)((c >> 8) & 0xFF);
    uint16_t b = (uint16_t)(c & 0xFF);
    return (uint16_t)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
}
static void gfx64_store_pixel(uint8_t *p, int bpp, uint32_t color)
{
    if (bpp == 32) {
        *(uint32_t *)p = color;
    } else if (bpp == 24) {
        p[0] = (uint8_t)(color & 0xFF);
        p[1] = (uint8_t)((color >> 8) & 0xFF);
        p[2] = (uint8_t)((color >> 16) & 0xFF);
    } else if (bpp == 16) {
        *(uint16_t *)p = gfx64_pack_rgb565(color);
    }
}
static uint32_t gfx64_load_pixel(const uint8_t *p, int bpp)
{
    if (bpp == 32) return *(const uint32_t *)p;
    if (bpp == 24) return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16);
    if (bpp == 16) {
        uint16_t v = *(const uint16_t *)p;
        uint32_t r = (uint32_t)(v >> 11) & 0x1F;
        uint32_t g = (uint32_t)(v >> 5) & 0x3F;
        uint32_t b = (uint32_t)v & 0x1F;
        /* 5/6/5 -> 8/8/8, 用高位复制补齐低 bits, 白仍是 0xFF。 */
        r = (r << 3) | (r >> 2);
        g = (g << 2) | (g >> 4);
        b = (b << 3) | (b >> 2);
        return (r << 16) | (g << 8) | b;
    }
    return 0;
}

int gfx64_clip_active(void) { return g_clip_on; }

/* SB-15: 帧提交锁。
 * 当前只有 BSP 桌面主循环一个写者，并发窗口尚未打开（AP 只跑 idle）。
 * 这把锁是为 SB-25「放开 AP 调度」预埋：一旦有第二个绘制者，
 * gfx_target 的切换与 8MB 帧拷贝必须互斥，否则整帧会落到错误缓冲。
 * 帧内容绘制（fill_rect / put_string / 面板 render）一律不加锁 ——
 * 它们写的是后台缓冲，只要目标不被抢走就是独占的。 */
static spinlock_t g_gfx_lock;

/* 设置渲染目标（用于分层渲染：静态层渲染到背景缓冲） */
void gfx64_set_target(uint8_t *fb)
{
    uint64_t gfx_f = spinlock_lock_irqsave(&g_gfx_lock);
    gfx_target = fb;
    spinlock_unlock_irqrestore(&g_gfx_lock, gfx_f);
}

/* 恢复渲染目标为前缓冲 */
void gfx64_set_target_front(void)
{
    uint64_t gfx_f = spinlock_lock_irqsave(&g_gfx_lock);
    gfx_target = front_buffer;
    spinlock_unlock_irqrestore(&g_gfx_lock, gfx_f);
}

/* P9: 双缓冲 — 渲染目标切到后台缓冲。
 * P4-A: 不再固定 1080p 下限，也不只增不减。按当前请求尺寸精确分配；
 * 切换模式时新缓冲就绪后再把旧缓冲放进退休表，延迟 1s 释放，避免
 * 无锁绘制路径在跨核切换瞬间继续写已释放页。 */
extern uint64_t pmm64_alloc_pages(uint64_t n);
extern void pmm64_free_pages(uint64_t phys_addr, size_t count);
extern uint64_t pit64_get_ticks(void);

/* 锁内调用：释放已过宽限期的退休后台缓冲。 */
static void back_buf_reap_locked(void)
{
    extern void serial_puts(uint16_t, const char *);
    extern void serial_puthex(uint16_t, uint32_t);
    uint64_t now = pit64_get_ticks();
    for (int i = 0; i < GFX_BB_RETIRED_MAX; i++) {
        if (!bb_retired[i].phys) continue;
        if (now - bb_retired[i].since < GFX_BB_GRACE_TICKS) continue;
        uint64_t phys = bb_retired[i].phys;
        uint64_t pages = bb_retired[i].pages;
        bb_retired[i].phys = 0;
        bb_retired[i].pages = 0;
        bb_retired[i].since = 0;
        pmm64_free_pages(phys, (size_t)pages);
        serial_puts(0x3F8, "[GFX-BB] reclaim pages=");
        serial_puthex(0x3F8, (uint32_t)pages);
        serial_puts(0x3F8, " bytes=");
        serial_puthex(0x3F8, (uint32_t)(pages * 4096));
        serial_puts(0x3F8, "\n");
    }
}

typedef struct {
    uint8_t *phys;      /* 目标后台缓冲（复用当前缓冲时等于 back_buffer） */
    uint64_t pages;
    int      owned;     /* 1 = 本次新分配，失败时需释放；0 = 复用当前同尺寸缓冲 */
} back_buf_plan_t;

/* 锁内调用：只准备目标尺寸的连续页并清零，不改当前 back_buffer/几何。
 * 这样模式切换失败时可以安全丢弃，不会出现新模式配旧尺寸缓冲的越界写。 */
static int back_buf_plan_prepare_locked(int w, int h, back_buf_plan_t *plan)
{
    back_buf_reap_locked();
    plan->phys = 0;
    plan->pages = 0;
    plan->owned = 0;
    if (w <= 0) w = (int)gfx_width;
    if (h <= 0) h = (int)gfx_height;
    uint64_t need = (uint64_t)w * (uint64_t)h * 4ULL;
    if (need < 4096) need = 4096;
    uint64_t pages = (need + 4095) / 4096;
    if (back_buffer && pages == back_buf_pages) {
        plan->phys = back_buffer;
        plan->pages = pages;
        return 0;
    }
    uint64_t phys = pmm64_alloc_pages(pages);
    if (!phys) return -1;
    uint8_t *buf = (uint8_t *)(uintptr_t)phys;
    /* pmm 给的是"可用的物理页", 不清零；首帧会整块推屏，必须自己清。 */
    uint64_t n = pages * 4096 / 8;
    uint64_t *q = (uint64_t *)buf;
    for (uint64_t k = 0; k < n; k++) q[k] = 0;
    plan->phys = buf;
    plan->pages = pages;
    plan->owned = 1;
    return 0;
}

/* 锁内调用：事务式提交已准备好的后台缓冲，旧缓冲进入退休表。 */
static void back_buf_plan_commit_locked(back_buf_plan_t *plan, int w, int h)
{
    if (!plan || !plan->phys) return;
    if (!plan->owned) {
        if (!gfx_target) gfx_target = back_buffer;
        return;
    }
    uint8_t *old_back = back_buffer;
    uint64_t old_pages = back_buf_pages;
    back_buffer = plan->phys;
    /* 切换时旧的 back_buffer 可能正是当前渲染目标；不跟着改就会把新模式的
     * 坐标写进旧缓冲，页故障在 CR2=旧缓冲+偏移。 */
    if (!gfx_target || gfx_target == old_back) gfx_target = back_buffer;
    back_buf_bytes = plan->pages * 4096;
    back_buf_pages = plan->pages;
    {
        extern void serial_puts(uint16_t, const char *);
        extern void serial_puthex(uint16_t, uint32_t);
        serial_puts(0x3F8, "[GFX-BB] pages=");
        serial_puthex(0x3F8, (uint32_t)plan->pages);
        serial_puts(0x3F8, " bytes=");
        serial_puthex(0x3F8, (uint32_t)(plan->pages * 4096));
        serial_puts(0x3F8, " old_pages=");
        serial_puthex(0x3F8, (uint32_t)old_pages);
        serial_puts(0x3F8, " w=");
        serial_puthex(0x3F8, (uint32_t)w);
        serial_puts(0x3F8, " h=");
        serial_puthex(0x3F8, (uint32_t)h);
        serial_puts(0x3F8, "\n");
    }
    if (old_back && old_pages) {
        uint64_t now = pit64_get_ticks();
        int slot = -1;
        for (int i = 0; i < GFX_BB_RETIRED_MAX; i++) {
            if (!bb_retired[i].phys) { slot = i; break; }
        }
        if (slot >= 0) {
            bb_retired[slot].phys = (uint64_t)(uintptr_t)old_back;
            bb_retired[slot].pages = old_pages;
            bb_retired[slot].since = now;
        } else {
            /* 极端连续扩容：退休表满则保留页面不立即释放，宁可暂时多占也不 UAF。 */
            extern void serial_puts(uint16_t, const char *);
            extern void serial_puthex(uint16_t, uint32_t);
            serial_puts(0x3F8, "[GFX-BB] retire-full keep pages=");
            serial_puthex(0x3F8, (uint32_t)old_pages);
            serial_puts(0x3F8, "\n");
        }
    }
    plan->owned = 0;
}

static void back_buf_plan_discard_locked(back_buf_plan_t *plan)
{
    if (!plan) return;
    if (plan->owned && plan->phys)
        pmm64_free_pages((uint64_t)(uintptr_t)plan->phys, (size_t)plan->pages);
    plan->phys = 0;
    plan->pages = 0;
    plan->owned = 0;
}

/* 兼容旧调用：一次性 reserve（准备并立即提交）。 */
static int back_buf_reserve_locked(int w, int h)
{
    back_buf_plan_t plan;
    if (back_buf_plan_prepare_locked(w, h, &plan) != 0) return -1;
    back_buf_plan_commit_locked(&plan, w, h);
    return 0;
}

static int back_buf_plan_prepare(int w, int h, back_buf_plan_t *plan)
{
    uint64_t gfx_f = spinlock_lock_irqsave(&g_gfx_lock);
    int rc = back_buf_plan_prepare_locked(w, h, plan);
    spinlock_unlock_irqrestore(&g_gfx_lock, gfx_f);
    return rc;
}

static void back_buf_plan_commit(back_buf_plan_t *plan, int w, int h)
{
    uint64_t gfx_f = spinlock_lock_irqsave(&g_gfx_lock);
    back_buf_plan_commit_locked(plan, w, h);
    spinlock_unlock_irqrestore(&g_gfx_lock, gfx_f);
}

static void back_buf_plan_discard(back_buf_plan_t *plan)
{
    uint64_t gfx_f = spinlock_lock_irqsave(&g_gfx_lock);
    back_buf_plan_discard_locked(plan);
    spinlock_unlock_irqrestore(&g_gfx_lock, gfx_f);
}

int gfx64_back_buffer_reserve(int w, int h)
{
    uint64_t gfx_f = spinlock_lock_irqsave(&g_gfx_lock);
    int rc = back_buf_reserve_locked(w, h);
    spinlock_unlock_irqrestore(&g_gfx_lock, gfx_f);
    return rc;
}

void gfx64_set_target_back(void)
{
    uint64_t gfx_f = spinlock_lock_irqsave(&g_gfx_lock);
    if (!back_buffer && !back_buf_alloc_ok) {
        if (back_buf_reserve_locked((int)gfx_width, (int)gfx_height) == 0)
            back_buf_alloc_ok = 1;
    }
    if (back_buffer) gfx_target = back_buffer;
    spinlock_unlock_irqrestore(&g_gfx_lock, gfx_f);
}

/* P9: 帧交换 — 将后台完整帧一次性拷贝到前台 (原子帧, 消除撕裂/中途帧)
 * GFX-02: 旧实现靠「临时改全局 gfx_target 再改回来」把目标指向前台，
 * 那段 8MB 拷贝期间任何别的绘制都会画到前台去（窗口期最长可达数毫秒）。
 * 这里改成显式传目标：blit 内部函数接受 dst，present 期间全局 gfx_target
 * 完全不动。 */
/* ---- 第一层：显示后端（见 display_backend.h）----
 * 现役只有 lfb：直接写线性帧缓冲。它就是把下面两段原来写死在
 * gfx64_present / gfx64_present_region 里的逻辑原样搬进来，
 * 所以改造前后画面必须逐像素一致。 */
static const display_backend_t *g_display = 0;

static int lfb_db_init(int w, int h, int pitch, int bpp, uint8_t *fb)
{
    (void)w; (void)h; (void)pitch; (void)bpp;
    front_buffer = fb;
    return 0;
}

static void lfb_db_present(void)
{
    gfx64_blit_to(front_buffer, back_buffer, 0, 0, (int)gfx_width, (int)gfx_height);
}

static void lfb_db_present_region(int x, int y, int w, int h)
{
    gfx64_blit_to(front_buffer, back_buffer, x, y, w, h);
}

static const display_backend_t lfb_backend = {
    "lfb", lfb_db_init, lfb_db_present, lfb_db_present_region
};

/* 供第二个后端读取渲染缓冲（display_mirror.c 用） */
uint8_t *gfx64_back_buffer(void) { return back_buffer; }
uint8_t *gfx64_front_raw(void) { return front_buffer; }
uint32_t gfx64_width_px(void) { return gfx_width; }
uint32_t gfx64_height_px(void) { return gfx_height; }
uint32_t gfx64_pitch_bytes(void) { return gfx_pitch; }

/* 运行时切换后端。抽象的意义就在这里：上层一行不改，写屏目标可以换。
 * 会重新调 init 绑定 —— lfb 因此把 front_buffer 指回显存。 */
void gfx64_set_display_backend(const display_backend_t *b)
{
    if (!b || !b->present) return;
    g_display = b;
    if (b->init) b->init((int)gfx_width, (int)gfx_height, (int)gfx_pitch, gfx_bpp, front_buffer);
}

/* ---- 后端等价性自检 ----
 * 这层抽象唯一的硬判据：同一帧分别经两个后端提交，读回比对必须一致。
 * 做法: 往后台缓冲写一个可复现的图案 -> lfb 提交 -> 从显存读回算 hash;
 *       切 mirror 提交 -> 从镜像缓冲读回算 hash; 两者相等才算抽象成立。
 * 只在启动时跑一次，跑完切回 lfb。 */
static uint32_t gfx_hash_rows(uint8_t *buf, uint32_t pitch, uint32_t rows, uint32_t w)
{
    uint32_t h = 2166136261u;
    for (uint32_t y = 0; y < rows; y++) {
        uint8_t *r = buf + (uint64_t)y * pitch;
        for (uint32_t i = 0; i < w * 4u; i++) {
            h ^= r[i];
            h *= 16777619u;
        }
    }
    return h;
}

/* 扫描输出原生字节 hash。32bpp 时与 gfx_hash_rows 同域；16/24bpp 用于
 * 和后台 32bpp 经过 scanout 转换后的期望字节比较。 */
static uint32_t gfx_hash_native(uint8_t *buf, uint32_t pitch, uint32_t rows,
                                uint32_t w, int bpp)
{
    uint32_t h = 2166136261u;
    uint32_t rb = (uint32_t)bpp / 8u;
    for (uint32_t y = 0; y < rows; y++) {
        uint8_t *r = buf + (uint64_t)y * pitch;
        for (uint32_t i = 0; i < w * rb; i++) {
            h ^= r[i];
            h *= 16777619u;
        }
    }
    return h;
}

/* 把后台 32bpp XRGB 按扫描输出格式打包后算 hash，作为 lfb 读回的期望值。
 * 16bpp 走 RGB565；24bpp 走 BGR 字节序。 */
static uint32_t gfx_hash_packed(uint8_t *back, uint32_t rows, uint32_t w, int bpp)
{
    uint32_t h = 2166136261u;
    for (uint32_t y = 0; y < rows; y++) {
        uint32_t *r = (uint32_t *)back + (uint64_t)y * w;
        for (uint32_t x = 0; x < w; x++) {
            uint32_t c = r[x];
            if (bpp == 16) {
                uint16_t v = gfx64_pack_rgb565(c);
                h ^= (uint8_t)(v & 0xFFu); h *= 16777619u;
                h ^= (uint8_t)(v >> 8);    h *= 16777619u;
            } else if (bpp == 24) {
                uint32_t b = c & 0xFFu, g = (c >> 8) & 0xFFu, rr = (c >> 16) & 0xFFu;
                h ^= (uint8_t)b;  h *= 16777619u;
                h ^= (uint8_t)g;  h *= 16777619u;
                h ^= (uint8_t)rr; h *= 16777619u;
            } else {
                h ^= (uint8_t)(c & 0xFFu);         h *= 16777619u;
                h ^= (uint8_t)((c >> 8) & 0xFFu);  h *= 16777619u;
                h ^= (uint8_t)((c >> 16) & 0xFFu); h *= 16777619u;
                h ^= (uint8_t)((c >> 24) & 0xFFu); h *= 16777619u;
            }
        }
    }
    return h;
}

int gfx64_display_backend_selftest(void)
{
    extern const display_backend_t display_mirror_backend;
    extern uint8_t *display_mirror_buffer(void);
    extern void vga_puts(const char *);
    extern void vga_put_hex(uint64_t);
    if (!gfx_initialized) {
        vga_puts("[GFXDB] skip: gfx not initialized\n");
        return -1;
    }
    /* 后台缓冲是首次 present/set_target_back 才分配的；桌面主循环还没进来，
     * 这里先把它拉起来，自检完再恢复成前台目标。 */
    if (!back_buffer) {
        extern void gfx64_set_target_back(void);
        extern void gfx64_set_target_front(void);
        gfx64_set_target_back();
        gfx64_set_target_front();
    }
    if (!back_buffer) {
        vga_puts("[GFXDB] skip: back buffer alloc failed\n");
        return -1;
    }
    if ((gfx_bpp != 16 && gfx_bpp != 24 && gfx_bpp != 32) || !gfx_pitch) {
        vga_puts("[GFXDB] skip: bpp=");
        vga_put_hex(gfx_bpp);
        vga_puts(" pitch=");
        vga_put_hex(gfx_pitch);
        vga_puts("\n");
        return -1;
    }

    uint32_t rows = (gfx_height < 64u) ? gfx_height : 64u;
    /* 可复现图案: 每行同色、行间递变。后台永远是 32bpp、行宽 width
     * 个像素，不能用扫描输出 pitch/4 当行距（16bpp 下会错行）。 */
    uint32_t sp = gfx_width;
    for (uint32_t y = 0; y < rows; y++) {
        uint32_t c = 0x00112233u + y * 0x01010101u;
        uint32_t *row = (uint32_t *)back_buffer + (uint64_t)y * sp;
        for (uint32_t x = 0; x < gfx_width; x++) row[x] = c;
    }

    /* ① lfb 提交, 从显存读回原生字节 */
    gfx64_set_display_backend(&lfb_backend);
    gfx64_present();
    uint32_t h_lfb = gfx_hash_native(front_buffer, gfx_pitch, rows, gfx_width, gfx_bpp);
    uint32_t h_exp = gfx_hash_packed(back_buffer, rows, gfx_width, gfx_bpp);

    /* ② mirror 提交, 从 32bpp RAM 镜像读回；镜像必须与后台逐字节一致 */
    gfx64_set_display_backend(&display_mirror_backend);
    uint8_t *mb = display_mirror_buffer();
    if (!mb) { gfx64_set_display_backend(&lfb_backend); return -2; }
    gfx64_present();
    uint32_t h_mir = gfx_hash_rows(mb, gfx_width * 4u, rows, gfx_width);
    uint32_t h_back = gfx_hash_rows(back_buffer, gfx_width * 4u, rows, gfx_width);

    /* 切回现役后端 */
    gfx64_set_display_backend(&lfb_backend);

    int ok = (h_mir == h_back) && (h_lfb == h_exp);
    vga_puts("[GFXDB] backend equivalence ");
    vga_puts(ok ? "PASS" : "FAIL");
    vga_puts(" bpp=");
    vga_put_hex(gfx_bpp);
    vga_puts(" lfb=");
    vga_put_hex(h_lfb);
    vga_puts(" exp=");
    vga_put_hex(h_exp);
    vga_puts(" mirror=");
    vga_put_hex(h_mir);
    vga_puts("\n");
    return ok ? 0 : -3;
}

void gfx64_present(void)
{
    if (!gfx_initialized) return;
    if (!back_buffer) return;
    if (!g_display || !g_display->present) return;
    uint64_t gfx_f = spinlock_lock_irqsave(&g_gfx_lock);
    back_buf_reap_locked();   /* P4-A: 宽限期到了才真正释放旧后台缓冲 */
    uint64_t t0 = gfx_rdtsc();
    g_display->present();
    gfx64_prof_present += gfx_rdtsc() - t0;
    spinlock_unlock_irqrestore(&g_gfx_lock, gfx_f);
}


/* Surface 雏形: 从后台缓冲抓一块矩形到调用方缓冲(窗口拖动快照),
 * 以及把这块快照贴回后台缓冲。目标始终是后台缓冲 —— 前台只在 present 时更新。 */
int gfx64_back_snapshot(void *dst, int x, int y, int w, int h)
{
    if (!back_buffer || !dst || w <= 0 || h <= 0) return 0;
    /* 后台缓冲固定 32bpp、width*4 紧排, 与扫描输出 bpp 无关。
     * 旧实现用 gfx_pitch/4 且非 32bpp 直接 return, 16bpp 下拖动快照会被禁用。 */
    int pitch32 = (int)gfx_width;
    int x0 = x, y0 = y, x1 = x + w, y1 = y + h;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if ((uint32_t)x1 > gfx_width) x1 = (int)gfx_width;
    if ((uint32_t)y1 > gfx_height) y1 = (int)gfx_height;
    if (x0 >= x1 || y0 >= y1) return 0;
    uint32_t *src = (uint32_t *)back_buffer;
    uint32_t *out = (uint32_t *)dst;
    for (int j = y0; j < y1; j++) {
        uint32_t *srow = src + j * pitch32 + x0;
        uint32_t *drow = out + (j - y) * w + (x0 - x);
        for (int i = 0; i < x1 - x0; i++) drow[i] = srow[i];
    }
    return 1;
}

int gfx64_back_restore(void *src, int x, int y, int w, int h)
{
    if (!back_buffer || !src || w <= 0 || h <= 0) return 0;
    uint64_t gfx_f = spinlock_lock_irqsave(&g_gfx_lock);
    int pitch32 = (int)gfx_width;
    int x0 = x, y0 = y, x1 = x + w, y1 = y + h;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if ((uint32_t)x1 > gfx_width) x1 = (int)gfx_width;
    if ((uint32_t)y1 > gfx_height) y1 = (int)gfx_height;
    uint32_t *dst = (uint32_t *)back_buffer;
    uint32_t *in = (uint32_t *)src;
    if (x0 < x1 && y0 < y1) {
        for (int j = y0; j < y1; j++) {
            uint32_t *drow = dst + j * pitch32 + x0;
            uint32_t *srow = in + (j - y) * w + (x0 - x);
            for (int i = 0; i < x1 - x0; i++) drow[i] = srow[i];
        }
    }
    spinlock_unlock_irqrestore(&g_gfx_lock, gfx_f);
    return 1;
}

/* P0 脏区: 只把后台缓冲的一块矩形提交到前台。
 * 光标每移动一次原实现都会整帧重绘 + 整帧 8MB 拷贝, 实际只为了搬一个 64x64 的光标;
 * 这里给光标合成提供"只拷两块"的路径。加锁与 gfx64_present 一致, 避免和整帧提交互斥。 */
void gfx64_present_region(int x, int y, int w, int h)
{
    if (!gfx_initialized || !back_buffer) return;
    if (w <= 0 || h <= 0) return;
    if (!g_display || !g_display->present_region) return;
    uint64_t gfx_f = spinlock_lock_irqsave(&g_gfx_lock);
    uint64_t t0 = gfx_rdtsc();
    g_display->present_region(x, y, w, h);
    gfx64_prof_present += gfx_rdtsc() - t0;
    spinlock_unlock_irqrestore(&g_gfx_lock, gfx_f);
}

/* 把圆角矩形直接写进 ARGB 缓冲(每像素 0xAARRGGBB), 边缘像素 alpha = coverage,
 * 圆角外保持 0(全透明)。corners 位掩码: 1=左上 2=右上 4=左下 8=右下, 0=四角直角。
 *
 * 为什么不能用 gfx64_fill_round_rect_aa: 那版是把圆角边缘与"目标缓冲的已有内容"
 * 混色。目标是透明 surface 时, 已有内容是 0(黑), 混出来就是灰边。这里改成直接
 * 写 coverage alpha, 由合成器去决定透过多少背景 —— 这是 Surface 的正确语义。 */
void gfx64_fill_round_rect_argb(void *buf, int bw, int bh,
                                int x, int y, int w, int h, int r,
                                uint32_t color, int corners)
{
    if (!buf || bw <= 0 || bh <= 0 || w <= 0 || h <= 0) return;
    if (r < 0) r = 0;
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    uint32_t *b32 = (uint32_t *)buf;
    uint32_t solid = 0xFF000000u | (color & 0x00FFFFFFu);

    /* 主体(含直角边) */
    for (int j = 0; j < h; j++) {
        int ty = y + j;
        if (ty < 0 || ty >= bh) continue;
        for (int i = 0; i < w; i++) {
            int tx = x + i;
            if (tx < 0 || tx >= bw) continue;
            b32[ty * bw + tx] = solid;
        }
    }
    if (r == 0 || corners == 0) return;

    int r2 = r * r;
    (void)r2;
    int r2o = (r <= 6) ? (r + 3) * (r + 3) : (r + 2) * (r + 2);
    int r2i = (r > 2) ? (r - 2) * (r - 2) : 0;
    int ak = (r <= 6) ? 96 : 128;

    int cxs[4] = { x + r,         x + w - 1 - r, x + r,         x + w - 1 - r };
    int cys[4] = { y + r,         y + r,         y + h - 1 - r, y + h - 1 - r };
    int sx[4]  = { -r - 2,        0,              -r - 2,        0 };
    int ex[4]  = { 0,             r + 2,          0,             r + 2 };
    int sy[4]  = { -r - 2,        -r - 2,         0,             0 };
    int ey[4]  = { 0,             0,             r + 2,         r + 2 };

    for (int c = 0; c < 4; c++) {
        if (!(corners & (1 << c))) continue;
        /* 先清成透明, 再按 coverage 写 —— 主体那遍已经把这块填满了 */
        for (int dy = sy[c]; dy <= ey[c]; dy++) {
            for (int dx = sx[c]; dx <= ex[c]; dx++) {
                int px = cxs[c] + dx, py = cys[c] + dy;
                if (px < 0 || py < 0 || px >= bw || py >= bh) continue;
                b32[py * bw + px] = 0;
            }
        }
        for (int dy = sy[c]; dy <= ey[c]; dy++) {
            for (int dx = sx[c]; dx <= ex[c]; dx++) {
                int d2 = dx * dx + dy * dy;
                if (d2 > r2o) continue;
                int px = cxs[c] + dx, py = cys[c] + dy;
                if (px < 0 || py < 0 || px >= bw || py >= bh) continue;
                if (d2 <= r2i) { b32[py * bw + px] = solid; continue; }
                uint32_t dist = math64_isqrt((uint32_t)d2);
                int delta = (int)dist - r;
                int alpha = 255 - (delta < 0 ? -delta : delta) * ak;
                if (alpha <= 0) continue;
                if (alpha > 255) alpha = 255;
                b32[py * bw + px] = ((uint32_t)alpha << 24) | (color & 0x00FFFFFFu);
            }
        }
    }
}

/* ARGB 图像合成(V0.59.10): 把 32bpp ARGB 源图(src, sw x sh)以 (dx,dy) 为左上角
 * 混合到当前渲染目标。opacity 是整体不透明度(0..255), 与每像素 alpha 相乘; 走裁剪。
 *
 * 这是 Surface 的第一步原语: 窗口有了自己的 ARGB buffer 之后, 合成器就靠它把
 * "带圆角透明"的窗口贴到屏幕上。以前所有绘制都是覆盖式写实色, 没有 alpha 通道,
 * 所以窗口一旦画进独立 buffer, 圆角外的像素就没有"透过"语义 —— 只能靠这个入口补上。
 * 像素格式与 gfx64 内部一致: 内存 32 位值为 0xAARRGGBB(小端下即 B,G,R,A 字节序)。 */
void gfx64_blend_image(void *src, int sw, int sh, int dx, int dy, int opacity)
{
    /* 源图固定 ARGB8888; 目标必须是 32bpp 合成缓冲(后台/surface)。
     * 16bpp 只影响扫描输出, 不应在这里按 gfx_bpp 提前退出 —— 这正是
     * 过去 cirrus 1024x768x16 下窗口 surface 完全不合成的原因。 */
    if (!gfx_initialized || !src || sw <= 0 || sh <= 0 || gfx64_target_bpp() != 32) return;
    if (opacity <= 0) return;
    uint8_t *dstb = gfx_target ? gfx_target : front_buffer;
    uint32_t *s32 = (uint32_t *)src;
    uint32_t *d32 = (uint32_t *)dstb;
    int pitch32 = gfx64_target_pitch_bytes() / 4;

    for (int j = 0; j < sh; j++) {
        int ty = dy + j;
        if (ty < 0 || (uint32_t)ty >= gfx_height) continue;
        if (g_clip_on && (ty < g_clip_y0 || ty >= g_clip_y1)) continue;
        uint32_t *srow = s32 + j * sw;
        uint32_t *drow = d32 + ty * pitch32;
        /* V0.59.23 已否决: 曾在这里加过"整行 alpha 全 255 就逐字拷贝"的快速路径。
         * 实测 blendK 12629 -> 6930(有效), 但 panelK 34273 -> 47423(反而 +38%), 整帧
         * 158722 -> 175260。原因是面板表面底色不是整行不透明, 探测那一遍白读;
         * 只有窗口表面命中了快速路径, 收益抵不过面板的探测开销。已回退。 */
        for (int i = 0; i < sw; i++) {
            int tx = dx + i;
            if (tx < 0 || (uint32_t)tx >= gfx_width) continue;
            if (g_clip_on && (tx < g_clip_x0 || tx >= g_clip_x1)) continue;
            uint32_t s = srow[i];
            int a = (int)((s >> 24) & 0xFF);
            if (opacity < 255) a = a * opacity / 255;
            if (a == 0) continue;
            uint32_t fg = s & 0x00FFFFFFu;
            uint32_t *p = drow + tx;
            if (a >= 255) { *p = fg; continue; }
            uint32_t bg = *p;
            int keep = 255 - a;
            int r = (int)((fg & 0xFF) * a / 255 + (bg & 0xFF) * keep / 255);
            int g = (int)(((fg >> 8) & 0xFF) * a / 255 + ((bg >> 8) & 0xFF) * keep / 255);
            int b = (int)(((fg >> 16) & 0xFF) * a / 255 + ((bg >> 16) & 0xFF) * keep / 255);
            *p = (bg & 0xFF000000u) | ((uint32_t)b << 16) | ((uint32_t)g << 8) | (uint32_t)r;
        }
    }
}

/* V0.59.24: 只遍历源图的一个子矩形, 逐像素语义与 gfx64_blend_image 完全一致。
 * 拖动时窗口/阴影整体平移 dx, 与上一帧重叠的那一大块在后台缓冲里已经是对的,
 * 真正"新出现"的只有移动方向前沿那一条 dx 宽的窄带 —— 拿整块 blend_image 去刷
 * 面积等于 (w+2pad)*(h+2pad) 的缓冲纯属浪费。用这个子矩形版本把遍历面积
 * 降到 dx*(h+2pad), 两个数量级的差距。 */
void gfx64_blend_image_sub(void *src, int sw, int sh, int sx, int sy,
                           int w, int h, int dx, int dy, int opacity)
{
    if (!gfx_initialized || !src || sw <= 0 || sh <= 0 || gfx64_target_bpp() != 32) return;
    if (opacity <= 0 || w <= 0 || h <= 0) return;
    if (sx < 0 || sy < 0 || sx >= sw || sy >= sh) return;
    if (w + sx > sw) w = sw - sx;
    if (h + sy > sh) h = sh - sy;
    uint8_t *dstb = gfx_target ? gfx_target : front_buffer;
    uint32_t *s32 = (uint32_t *)src;
    uint32_t *d32 = (uint32_t *)dstb;
    int pitch32 = gfx64_target_pitch_bytes() / 4;
    for (int j = 0; j < h; j++) {
        int ty = dy + j;
        if (ty < 0 || (uint32_t)ty >= gfx_height) continue;
        if (g_clip_on && (ty < g_clip_y0 || ty >= g_clip_y1)) continue;
        uint32_t *srow = s32 + (long)(sy + j) * sw + sx;
        uint32_t *drow = d32 + ty * pitch32;
        for (int i = 0; i < w; i++) {
            int tx = dx + i;
            if (tx < 0 || (uint32_t)tx >= gfx_width) continue;
            if (g_clip_on && (tx < g_clip_x0 || tx >= g_clip_x1)) continue;
            uint32_t s = srow[i];
            int a = (int)((s >> 24) & 0xFF);
            if (opacity < 255) a = a * opacity / 255;
            if (a == 0) continue;
            uint32_t fg = s & 0x00FFFFFFu;
            uint32_t *p = drow + tx;
            if (a >= 255) { *p = fg; continue; }
            uint32_t bg = *p;
            int keep = 255 - a;
            int rr = (int)((fg & 0xFF) * a / 255 + (bg & 0xFF) * keep / 255);
            int gg = (int)(((fg >> 8) & 0xFF) * a / 255 + ((bg >> 8) & 0xFF) * keep / 255);
            int bb = (int)(((fg >> 16) & 0xFF) * a / 255 + ((bg >> 16) & 0xFF) * keep / 255);
            *p = (bg & 0xFF000000u) | ((uint32_t)bb << 16) | ((uint32_t)gg << 8) | (uint32_t)rr;
        }
    }
}

/* 复制背景缓冲区域到帧缓冲（整行64位复制，分层渲染用） */
extern void *memcpy(void *dst, const void *src, size_t n);

/* 32bpp XRGB 源 -> 任意扫描输出 bpp。源/目标 pitch 分开传:
 *   源(后台缓冲/背景缓冲)固定 width*4 紧排;
 *   目标(前台 LFB)按引导器给的 gfx_pitch, 可能是 16/24/32bpp。
 * 旧实现两者都套 gfx_pitch, 16bpp 时既没有分支, 24bpp 还会按 3 字节步长
 * 移动 32bpp 源指针 —— 这里一并纠正。 */
static void gfx64_blit_rect32(uint8_t *dst, int dst_pitch, int dst_bpp,
                             uint8_t *src, int src_pitch,
                             int x, int y, int w, int h)
{
    int x0 = x, y0 = y, x1 = x + w, y1 = y + h;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if ((uint32_t)x1 > gfx_width) x1 = (int)gfx_width;
    if ((uint32_t)y1 > gfx_height) y1 = (int)gfx_height;
    if (x0 >= x1 || y0 >= y1) return;

    int n = x1 - x0;
    for (int j = y0; j < y1; j++) {
        const uint8_t *srow = src + (size_t)j * src_pitch + (size_t)x0 * 4u;
        uint8_t *drow = dst + (size_t)j * dst_pitch + (size_t)x0 * (dst_bpp / 8);
        if (dst_bpp == 32) {
            memcpy(drow, srow, (size_t)n * 4u);
        } else if (dst_bpp == 16) {
            uint16_t *d = (uint16_t *)drow;
            const uint32_t *s = (const uint32_t *)srow;
            for (int i = 0; i < n; i++) d[i] = gfx64_pack_rgb565(s[i]);
        } else if (dst_bpp == 24) {
            uint8_t *d = drow;
            const uint32_t *s = (const uint32_t *)srow;
            for (int i = 0; i < n; i++) {
                uint32_t c = s[i];
                d[0] = (uint8_t)(c & 0xFF);
                d[1] = (uint8_t)((c >> 8) & 0xFF);
                d[2] = (uint8_t)((c >> 16) & 0xFF);
                d += 3;
            }
        }
    }
}

void gfx64_blit_to(uint8_t *dstfb, uint8_t *bg, int x, int y, int w, int h)
{
    if (!gfx_initialized || !bg || !dstfb) return;
    /* 目标识别: 前台用扫描输出格式, 其余(后台/静态层)是 32bpp 紧排。
     * 源始终是 32bpp 后台/背景缓冲, pitch = width*4。 */
    int dst_is_front = (dstfb == front_buffer);
    int dst_bpp = dst_is_front ? gfx_bpp : 32;
    int dst_pitch = dst_is_front ? (int)gfx_pitch : (int)gfx_width * 4;
    int src_pitch = (int)gfx_width * 4;
    gfx64_blit_rect32(dstfb, dst_pitch, dst_bpp, bg, src_pitch, x, y, w, h);
}

/* 兼容旧调用点：目标取当前渲染目标 */
void gfx64_blit_background(uint8_t *bg, int x, int y, int w, int h)
{
    uint64_t gfx_f = spinlock_lock_irqsave(&g_gfx_lock);
    uint8_t *dst = gfx_target ? gfx_target : front_buffer;
    spinlock_unlock_irqrestore(&g_gfx_lock, gfx_f);
    gfx64_blit_to(dst, bg, x, y, w, h);
}

/* 外部函数 */
extern void vga_puts(const char *str);
extern void vga_put_hex(uint64_t val);
extern void *memset(void *dst, int val, size_t n);
extern void *memcpy(void *dst, const void *src, size_t n);

/* TrueType字体支持 */
extern int ttf64_render_char(uint32_t ch, int pixel_size, uint8_t *bitmap,
                              int *w, int *h, int *x, int *y);
extern int ttf64_is_loaded(void);
extern void ttf64_get_metrics(int pixel_size, int *ascent, int *descent, int *line_gap);
extern int ttf64_init_cjk(const uint8_t *data, uint32_t size);
extern int ttf64_render_char_cjk(uint32_t ch, int pixel_size, uint8_t *bitmap,
                                 int *w, int *h, int *x, int *y);
extern int ttf64_cjk_is_loaded(void);
extern int ttf64_init_term(const uint8_t *data, uint32_t size);
extern int ttf64_render_char_term(uint32_t ch, int pixel_size, uint8_t *bitmap,
                                  int *w, int *h, int *x, int *y);
extern int ttf64_get_term_advance(uint32_t ch, int pixel_size);
extern void ttf64_get_term_metrics(int pixel_size, int *ascent, int *descent, int *line_gap);
extern int ttf64_term_has(uint32_t ch);
extern int ttf64_term_is_loaded(void);
extern int ttf64_term_selftest(void);

#define GFX_FACE_UI   0
#define GFX_FACE_TERM 1
static int gfx_font_face = GFX_FACE_UI;

static int gfx_ttf_size = 16;  /* TrueType字体大小 */
static int gfx_ttf_ascent = 14; /* 缓存的字体ascent，避免每次渲染都调用浮点函数 */
static int gfx_use_ttf = 0;     /* 是否使用TrueType字体 */
static int gfx_text_alpha = 255; /* 全局文字 alpha, 仅锁屏溶解等过渡使用; 默认 255 不改变既有画面 */

void gfx64_set_text_alpha(int alpha)
{
    if (alpha < 0) alpha = 0;
    if (alpha > 255) alpha = 255;
    gfx_text_alpha = alpha;
}

/* 8x16 ASCII字体（简化版，前128字符） */
const uint8_t font8x16[128][16] = {
    [0x20] = {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},  /* space */
    [0x21] = {0x18,0x18,0x18,0x18,0x18,0x18,0x18,0x18,0x18,0x18,0x00,0x00,0x18,0x18,0x00,0x00},  /* ! */
    [0x22] = {0x6C,0x6C,0x6C,0x6C,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00},  /* " */
    [0x23] = {0x6C,0x6C,0x6C,0xFE,0x6C,0x6C,0x6C,0xFE,0x6C,0x6C,0x6C,0x00,0x00,0x00,0x00,0x00},  /* # */
    [0x24] = {0x18,0x7E,0xC0,0x7C,0x06,0x7C,0xC0,0x7E,0x18,0x00,0x00,0x00,0x00,0x00,0x00,0x00},  /* $ */
    [0x25] = {0x00,0xC6,0xC6,0x0C,0x18,0x30,0x60,0xC6,0xC6,0x00,0x00,0x00,0x00,0x00,0x00,0x00},  /* % */
    [0x26] = {0x38,0x6C,0x6C,0x38,0x76,0xDC,0xCC,0x76,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00},  /* & */
    [0x27] = {0x30,0x30,0x30,0x60,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00},  /* ' */
    [0x28] = {0x0C,0x18,0x30,0x30,0x30,0x30,0x30,0x18,0x0C,0x00,0x00,0x00,0x00,0x00,0x00,0x00},  /* ( */
    [0x29] = {0x30,0x18,0x0C,0x0C,0x0C,0x0C,0x0C,0x18,0x30,0x00,0x00,0x00,0x00,0x00,0x00,0x00},  /* ) */
    [0x2A] = {0x00,0x66,0x3C,0xFF,0x3C,0x66,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00},  /* * */
    [0x2B] = {0x00,0x18,0x18,0x18,0x7E,0x18,0x18,0x18,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00},  /* + */
    [0x2C] = {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x18,0x18,0x18,0x30,0x00,0x00,0x00,0x00,0x00},  /* , */
    [0x2D] = {0x00,0x00,0x00,0x00,0x7E,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00},  /* - */
    [0x2E] = {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x18,0x18,0x00,0x00,0x00,0x00,0x00,0x00,0x00},  /* . */
    [0x2F] = {0x06,0x0C,0x0C,0x18,0x18,0x30,0x30,0x60,0x60,0x00,0x00,0x00,0x00,0x00,0x00,0x00},  /* / */
    [0x30] = {0x7C,0xC6,0xC6,0xCE,0xD6,0xE6,0xC6,0xC6,0x7C,0x00,0x00,0x00,0x00,0x00,0x00,0x00},  /* 0 */
    [0x31] = {0x18,0x38,0x78,0x18,0x18,0x18,0x18,0x18,0x7E,0x00,0x00,0x00,0x00,0x00,0x00,0x00},  /* 1 */
    [0x32] = {0x7C,0xC6,0x06,0x0C,0x18,0x30,0x60,0xC6,0xFE,0x00,0x00,0x00,0x00,0x00,0x00,0x00},  /* 2 */
    [0x33] = {0x7C,0xC6,0x06,0x06,0x3C,0x06,0x06,0xC6,0x7C,0x00,0x00,0x00,0x00,0x00,0x00,0x00},  /* 3 */
    [0x34] = {0x0C,0x1C,0x3C,0x6C,0xCC,0xFE,0x0C,0x0C,0x1E,0x00,0x00,0x00,0x00,0x00,0x00,0x00},  /* 4 */
    [0x35] = {0xFE,0xC0,0xC0,0xC0,0xFC,0x06,0x06,0xC6,0x7C,0x00,0x00,0x00,0x00,0x00,0x00,0x00},  /* 5 */
    [0x36] = {0x38,0x60,0xC0,0xC0,0xFC,0xC6,0xC6,0xC6,0x7C,0x00,0x00,0x00,0x00,0x00,0x00,0x00},  /* 6 */
    [0x37] = {0xFE,0xC6,0x06,0x0C,0x18,0x30,0x30,0x30,0x30,0x00,0x00,0x00,0x00,0x00,0x00,0x00},  /* 7 */
    [0x38] = {0x7C,0xC6,0xC6,0xC6,0x7C,0xC6,0xC6,0xC6,0x7C,0x00,0x00,0x00,0x00,0x00,0x00,0x00},  /* 8 */
    [0x39] = {0x7C,0xC6,0xC6,0xC6,0x7E,0x06,0x06,0x0C,0x78,0x00,0x00,0x00,0x00,0x00,0x00,0x00},  /* 9 */
    [0x3A] = {0x00,0x00,0x18,0x18,0x00,0x00,0x18,0x18,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00},  /* : */
    [0x3B] = {0x00,0x00,0x18,0x18,0x00,0x00,0x18,0x18,0x30,0x00,0x00,0x00,0x00,0x00,0x00,0x00},  /* ; */
    [0x3C] = {0x06,0x0C,0x18,0x30,0x60,0x30,0x18,0x0C,0x06,0x00,0x00,0x00,0x00,0x00,0x00,0x00},  /* < */
    [0x3D] = {0x00,0x00,0x7E,0x00,0x00,0x7E,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00},  /* = */
    [0x3E] = {0x60,0x30,0x18,0x0C,0x06,0x0C,0x18,0x30,0x60,0x00,0x00,0x00,0x00,0x00,0x00,0x00},  /* > */
    [0x3F] = {0x7C,0xC6,0xC6,0x0C,0x18,0x18,0x00,0x18,0x18,0x00,0x00,0x00,0x00,0x00,0x00,0x00},  /* ? */
    [0x40] = {0x7C,0xC6,0xC6,0xDE,0xDE,0xDE,0xC0,0xC0,0x7C,0x00,0x00,0x00,0x00,0x00,0x00,0x00},  /* @ */
    [0x41] = {0x38,0x6C,0xC6,0xC6,0xFE,0xC6,0xC6,0xC6,0xC6,0x00,0x00,0x00,0x00,0x00,0x00,0x00},  /* A */
    [0x42] = {0xFC,0x66,0x66,0x66,0x7C,0x66,0x66,0x66,0xFC,0x00,0x00,0x00,0x00,0x00,0x00,0x00},  /* B */
    [0x43] = {0x3C,0x66,0xC2,0xC0,0xC0,0xC0,0xC2,0x66,0x3C,0x00,0x00,0x00,0x00,0x00,0x00,0x00},  /* C */
    [0x44] = {0xF8,0x6C,0x66,0x66,0x66,0x66,0x66,0x6C,0xF8,0x00,0x00,0x00,0x00,0x00,0x00,0x00},  /* D */
    [0x45] = {0xFE,0x66,0x62,0x68,0x78,0x68,0x62,0x66,0xFE,0x00,0x00,0x00,0x00,0x00,0x00,0x00},  /* E */
    [0x46] = {0xFE,0x66,0x62,0x68,0x78,0x68,0x60,0x60,0xF0,0x00,0x00,0x00,0x00,0x00,0x00,0x00},  /* F */
    [0x47] = {0x3C,0x66,0xC2,0xC0,0xC0,0xDE,0xC6,0x66,0x3A,0x00,0x00,0x00,0x00,0x00,0x00,0x00},  /* G */
    [0x48] = {0xC6,0xC6,0xC6,0xC6,0xFE,0xC6,0xC6,0xC6,0xC6,0x00,0x00,0x00,0x00,0x00,0x00,0x00},  /* H */
    [0x49] = {0x3C,0x18,0x18,0x18,0x18,0x18,0x18,0x18,0x3C,0x00,0x00,0x00,0x00,0x00,0x00,0x00},  /* I */
    [0x4A] = {0x1E,0x0C,0x0C,0x0C,0x0C,0x0C,0xCC,0xCC,0x78,0x00,0x00,0x00,0x00,0x00,0x00,0x00},  /* J */
    [0x4B] = {0xE6,0x66,0x6C,0x6C,0x78,0x6C,0x66,0x66,0xE6,0x00,0x00,0x00,0x00,0x00,0x00,0x00},  /* K */
    [0x4C] = {0xF0,0x60,0x60,0x60,0x60,0x60,0x62,0x66,0xFE,0x00,0x00,0x00,0x00,0x00,0x00,0x00},  /* L */
    [0x4D] = {0xC6,0xEE,0xFE,0xFE,0xD6,0xC6,0xC6,0xC6,0xC6,0x00,0x00,0x00,0x00,0x00,0x00,0x00},  /* M */
    [0x4E] = {0xC6,0xE6,0xF6,0xFE,0xDE,0xCE,0xC6,0xC6,0xC6,0x00,0x00,0x00,0x00,0x00,0x00,0x00},  /* N */
    [0x4F] = {0x7C,0xC6,0xC6,0xC6,0xC6,0xC6,0xC6,0xC6,0x7C,0x00,0x00,0x00,0x00,0x00,0x00,0x00},  /* O */
    [0x50] = {0xFC,0x66,0x66,0x66,0x7C,0x60,0x60,0x60,0xF0,0x00,0x00,0x00,0x00,0x00,0x00,0x00},  /* P */
    [0x51] = {0x7C,0xC6,0xC6,0xC6,0xC6,0xC6,0xD6,0xDE,0x7C,0x06,0x00,0x00,0x00,0x00,0x00,0x00},  /* Q */
    [0x52] = {0xFC,0x66,0x66,0x66,0x7C,0x6C,0x66,0x66,0xE6,0x00,0x00,0x00,0x00,0x00,0x00,0x00},  /* R */
    [0x53] = {0x7C,0xC6,0x60,0x60,0x38,0x0C,0x0C,0xC6,0x7C,0x00,0x00,0x00,0x00,0x00,0x00,0x00},  /* S */
    [0x54] = {0x7E,0x7E,0x5A,0x18,0x18,0x18,0x18,0x18,0x3C,0x00,0x00,0x00,0x00,0x00,0x00,0x00},  /* T */
    [0x55] = {0xC6,0xC6,0xC6,0xC6,0xC6,0xC6,0xC6,0xC6,0x7C,0x00,0x00,0x00,0x00,0x00,0x00,0x00},  /* U */
    [0x56] = {0xC6,0xC6,0xC6,0xC6,0xC6,0xC6,0xC6,0x6C,0x38,0x00,0x00,0x00,0x00,0x00,0x00,0x00},  /* V */
    [0x57] = {0xC6,0xC6,0xC6,0xC6,0xD6,0xD6,0xFE,0xEE,0xC6,0x00,0x00,0x00,0x00,0x00,0x00,0x00},  /* W */
    [0x58] = {0xC6,0xC6,0x6C,0x7C,0x38,0x7C,0x6C,0xC6,0xC6,0x00,0x00,0x00,0x00,0x00,0x00,0x00},  /* X */
    [0x59] = {0x66,0x66,0x66,0x66,0x3C,0x18,0x18,0x18,0x3C,0x00,0x00,0x00,0x00,0x00,0x00,0x00},  /* Y */
    [0x5A] = {0xFE,0xC6,0x86,0x0C,0x18,0x30,0x60,0xC6,0xFE,0x00,0x00,0x00,0x00,0x00,0x00,0x00},  /* Z */
    [0x5B] = {0x3C,0x30,0x30,0x30,0x30,0x30,0x30,0x30,0x3C,0x00,0x00,0x00,0x00,0x00,0x00,0x00},  /* [ */
    [0x5C] = {0x60,0x60,0x30,0x30,0x18,0x18,0x0C,0x0C,0x06,0x00,0x00,0x00,0x00,0x00,0x00,0x00},  /* \ */
    [0x5D] = {0x3C,0x0C,0x0C,0x0C,0x0C,0x0C,0x0C,0x0C,0x3C,0x00,0x00,0x00,0x00,0x00,0x00,0x00},  /* ] */
    [0x5E] = {0x18,0x3C,0x66,0xC3,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00},  /* ^ */
    [0x5F] = {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0xFF,0x00,0x00,0x00,0x00,0x00,0x00},  /* _ */
    [0x61] = {0x00,0x00,0x00,0x78,0x0C,0x7C,0xCC,0xCC,0x76,0x00,0x00,0x00,0x00,0x00,0x00,0x00},  /* a */
    [0x62] = {0xE0,0x60,0x60,0x78,0x6C,0x66,0x66,0x66,0x7C,0x00,0x00,0x00,0x00,0x00,0x00,0x00},  /* b */
    [0x63] = {0x00,0x00,0x00,0x7C,0xC6,0xC0,0xC0,0xC6,0x7C,0x00,0x00,0x00,0x00,0x00,0x00,0x00},  /* c */
    [0x64] = {0x1C,0x0C,0x0C,0x3C,0x6C,0xCC,0xCC,0xCC,0x76,0x00,0x00,0x00,0x00,0x00,0x00,0x00},  /* d */
    [0x65] = {0x00,0x00,0x00,0x7C,0xC6,0xFE,0xC0,0xC6,0x7C,0x00,0x00,0x00,0x00,0x00,0x00,0x00},  /* e */
    [0x66] = {0x38,0x6C,0x6C,0x60,0xF0,0x60,0x60,0x60,0xF0,0x00,0x00,0x00,0x00,0x00,0x00,0x00},  /* f */
    [0x67] = {0x00,0x00,0x00,0x76,0xCC,0xCC,0xCC,0x7C,0x0C,0xCC,0x78,0x00,0x00,0x00,0x00,0x00},  /* g */
    [0x68] = {0xE0,0x60,0x60,0x78,0x6C,0x66,0x66,0x66,0xE6,0x00,0x00,0x00,0x00,0x00,0x00,0x00},  /* h */
    [0x69] = {0x18,0x18,0x00,0x38,0x18,0x18,0x18,0x18,0x3C,0x00,0x00,0x00,0x00,0x00,0x00,0x00},  /* i */
    [0x6A] = {0x06,0x06,0x00,0x0E,0x06,0x06,0x06,0x06,0x06,0x66,0x3C,0x00,0x00,0x00,0x00,0x00},  /* j */
    [0x6B] = {0xE0,0x60,0x60,0x66,0x6C,0x78,0x78,0x6C,0xE6,0x00,0x00,0x00,0x00,0x00,0x00,0x00},  /* k */
    [0x6C] = {0x38,0x18,0x18,0x18,0x18,0x18,0x18,0x18,0x3C,0x00,0x00,0x00,0x00,0x00,0x00,0x00},  /* l */
    [0x6D] = {0x00,0x00,0x00,0xEC,0xFE,0xD6,0xD6,0xD6,0xC6,0x00,0x00,0x00,0x00,0x00,0x00,0x00},  /* m */
    [0x6E] = {0x00,0x00,0x00,0xDC,0x66,0x66,0x66,0x66,0x66,0x00,0x00,0x00,0x00,0x00,0x00,0x00},  /* n */
    [0x6F] = {0x00,0x00,0x00,0x7C,0xC6,0xC6,0xC6,0xC6,0x7C,0x00,0x00,0x00,0x00,0x00,0x00,0x00},  /* o */
    [0x70] = {0x00,0x00,0x00,0xDC,0x66,0x66,0x66,0x7C,0x60,0x60,0xF0,0x00,0x00,0x00,0x00,0x00},  /* p */
    [0x71] = {0x00,0x00,0x00,0x76,0xCC,0xCC,0xCC,0x7C,0x0C,0x0C,0x1E,0x00,0x00,0x00,0x00,0x00},  /* q */
    [0x72] = {0x00,0x00,0x00,0xDC,0x76,0x66,0x60,0x60,0xF0,0x00,0x00,0x00,0x00,0x00,0x00,0x00},  /* r */
    [0x73] = {0x00,0x00,0x00,0x7C,0xC0,0x7C,0x06,0xC6,0x7C,0x00,0x00,0x00,0x00,0x00,0x00,0x00},  /* s */
    [0x74] = {0x30,0x30,0xFC,0x30,0x30,0x30,0x36,0x36,0x1C,0x00,0x00,0x00,0x00,0x00,0x00,0x00},  /* t */
    [0x75] = {0x00,0x00,0x00,0xCC,0xCC,0xCC,0xCC,0xCC,0x76,0x00,0x00,0x00,0x00,0x00,0x00,0x00},  /* u */
    [0x76] = {0x00,0x00,0x00,0xC6,0xC6,0xC6,0xC6,0x6C,0x38,0x00,0x00,0x00,0x00,0x00,0x00,0x00},  /* v */
    [0x77] = {0x00,0x00,0x00,0xC6,0xC6,0xD6,0xD6,0xFE,0x6C,0x00,0x00,0x00,0x00,0x00,0x00,0x00},  /* w */
    [0x78] = {0x00,0x00,0x00,0xC6,0x6C,0x38,0x38,0x6C,0xC6,0x00,0x00,0x00,0x00,0x00,0x00,0x00},  /* x */
    [0x79] = {0x00,0x00,0x00,0xC6,0xC6,0xC6,0xC6,0x7E,0x06,0x0C,0x78,0x00,0x00,0x00,0x00,0x00},  /* y */
    [0x7A] = {0x00,0x00,0x00,0xFE,0x0C,0x18,0x30,0x60,0xFE,0x00,0x00,0x00,0x00,0x00,0x00,0x00},  /* z */
};

/* 设置图形模式信息（由bootloader或内核调用） */
void gfx64_set_mode(int width, int height, int pitch, int bpp, uint8_t *fb)
{
    /* 第一层：注册显示后端。当前只有 lfb；换成 virtio/VBE 后端只需改这一行。
     * 放在加锁之前 —— 只是指针赋值，且 init 需要在这个临界区里被调用。 */
    g_display = &lfb_backend;
    uint64_t gfx_f = spinlock_lock_irqsave(&g_gfx_lock);
    gfx_fb_info.width = width;
    gfx_fb_info.height = height;
    gfx_fb_info.pitch = pitch;
    gfx_fb_info.bpp = bpp;
    gfx_fb_info.framebuffer = fb;
    if (g_display && g_display->init) g_display->init(width, height, pitch, bpp, fb);

    vga_puts("[GFX64] Mode set: ");
    vga_put_hex(width);
    vga_puts("x");
    vga_put_hex(height);
    vga_puts("x");
    vga_put_hex(bpp);
    vga_puts(" pitch=");
    vga_put_hex(pitch);
    vga_puts(" fb=");
    vga_put_hex((uint64_t)fb);
    vga_puts("\n");
    spinlock_unlock_irqrestore(&g_gfx_lock, gfx_f);

    gfx_initialized = 1;
    /* 模式变了，旧的屏幕级裁剪框可能比新屏大/小；先恢复整屏。 */
    gfx64_clip_disable();
    /* V0.13.60: 图形模式接管后关闭早期文本镜像, 避免覆盖桌面 */
    extern void early_fb_text_disable(void);
    early_fb_text_disable();
}

/* 写入像素到当前渲染目标（默认前缓冲/显存） */
void gfx64_put_pixel(int x, int y, uint32_t color)
{
    if (!gfx_initialized) return;
    if (g_clip_on && (x < g_clip_x0 || y < g_clip_y0 || x >= g_clip_x1 || y >= g_clip_y1)) return;
    if (g_rt_buf) {
        x -= g_rt_ox;
        y -= g_rt_oy;
        if (x < 0 || y < 0 || x >= g_rt_w || y >= g_rt_h) return;
        /* surface 一律 32bpp XRGB8888; 透明只由圆角外的空白承担, 这里写不透明,
         * 否则合成时整块会被当透明而消失。 */
        ((uint32_t *)g_rt_buf)[y * gfx64_cur_pitch32() + x] = 0xFF000000u | (color & 0x00FFFFFFu);
        return;
    }
    if (x < 0 || y < 0 || (uint32_t)x >= gfx_width || (uint32_t)y >= gfx_height) return;
    uint8_t *dst = gfx_target ? gfx_target : front_buffer;
    gfx64_store_pixel(dst + (size_t)y * gfx64_target_pitch_bytes() + (size_t)x * (gfx64_target_bpp() / 8),
                      gfx64_target_bpp(), color);
}

/* 读取像素（当前渲染目标） */
uint32_t gfx64_get_pixel(int x, int y)
{
    if (!gfx_initialized) return 0;
    if (g_clip_on && (x < g_clip_x0 || y < g_clip_y0 || x >= g_clip_x1 || y >= g_clip_y1)) return 0;
    if (g_rt_buf) {
        x -= g_rt_ox;
        y -= g_rt_oy;
        if (x < 0 || y < 0 || x >= g_rt_w || y >= g_rt_h) return 0;
        return ((uint32_t *)g_rt_buf)[y * gfx64_cur_pitch32() + x];
    }
    if (x < 0 || y < 0 || (uint32_t)x >= gfx_width || (uint32_t)y >= gfx_height) return 0;
    uint8_t *dst = gfx_target ? gfx_target : front_buffer;
    int bpp = gfx64_target_bpp();
    return gfx64_load_pixel(dst + (size_t)y * gfx64_target_pitch_bytes() + (size_t)x * (bpp / 8), bpp);
}

/* 填充矩形（整行填充，避免逐像素函数调用开销；V0.13.3 渲染加速） */
void gfx64_fill_rect(int x, int y, int w, int h, uint32_t color)
{
    if (!gfx_initialized) return;
    int x0 = x, x1 = x + w;
    int y0 = y, y1 = y + h;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if ((uint32_t)x1 > gfx_width) x1 = (int)gfx_width;
    if ((uint32_t)y1 > gfx_height) y1 = (int)gfx_height;
    if (g_clip_on) {
        if (x0 < g_clip_x0) x0 = g_clip_x0;
        if (y0 < g_clip_y0) y0 = g_clip_y0;
        if (x1 > g_clip_x1) x1 = g_clip_x1;
        if (y1 > g_clip_y1) y1 = g_clip_y1;
    }
    if (x0 >= x1 || y0 >= y1) return;
    if (g_rt_buf) {
        /* 平移到缓冲坐标并夹进缓冲边界 */
        x0 -= g_rt_ox; x1 -= g_rt_ox;
        y0 -= g_rt_oy; y1 -= g_rt_oy;
        if (x0 < 0) x0 = 0;
        if (y0 < 0) y0 = 0;
        if (x1 > g_rt_w) x1 = g_rt_w;
        if (y1 > g_rt_h) y1 = g_rt_h;
        if (x0 >= x1 || y0 >= y1) return;
        uint32_t *base = (uint32_t *)g_rt_buf;
        int pitch32 = gfx64_cur_pitch32();
        uint32_t solid = 0xFF000000u | (color & 0x00FFFFFFu);
        for (int j = y0; j < y1; j++) {
            uint32_t *row = base + j * pitch32 + x0;
            uint32_t *end = row + (x1 - x0);
            while (row < end) *row++ = solid;
        }
        return;
    }
    uint8_t *dst = gfx_target ? gfx_target : front_buffer;
    int bpp = gfx64_target_bpp();
    int pitch = gfx64_target_pitch_bytes();

    if (bpp == 32) {
        /* 32bpp 整行填充走 rep stosl：TCG 下逐像素存储大块填充很慢。 */
        uint32_t *base = (uint32_t *)dst;
        int pitch32 = pitch / 4;
        for (int j = y0; j < y1; j++) {
            uint32_t *row = base + j * pitch32 + x0;
            size_t cnt = (size_t)(x1 - x0);
            uint32_t v = color;
            __asm__ volatile("cld; rep stosl" : "+D"(row), "+c"(cnt)
                             : "a"(v) : "memory");
        }
    } else if (bpp == 24) {
        uint8_t *base = dst;
        uint8_t r = color & 0xFF, g = (color >> 8) & 0xFF, b = (color >> 16) & 0xFF;
        for (int j = y0; j < y1; j++) {
            uint8_t *row = base + (size_t)j * pitch + (size_t)x0 * 3;
            for (int i = x0; i < x1; i++) {
                row[0] = r; row[1] = g; row[2] = b;
                row += 3;
            }
        }
    } else if (bpp == 16) {
        uint16_t v = gfx64_pack_rgb565(color);
        for (int j = y0; j < y1; j++) {
            uint16_t *row = (uint16_t *)(dst + (size_t)j * pitch + (size_t)x0 * 2);
            for (int i = x0; i < x1; i++) *row++ = v;
        }
    }
}

/* 绘制字符（支持TrueType和8x16位图），返回字符宽度 */
/* TTF字符位图缓存：避免每帧重新栅格化字形（V0.13.3 渲染加速）
 * V0.13.4: 缓存key升为uint32, 支持CJK码点
 * V0.13.6: 缓存扩容至64并支持锁定槽(桌面大时钟48px字形锁定, 防止环形替换
 *          挤出后 miss 重光栅化带来的时序竞态 -- 间歇性"时钟消失"根因) */
/* V0.58.3: 24 槽对一屏上百个 (字符,字号) 组合几乎必然全未命中 —— 缓存等于没有,
 * 每次重绘都要重新光栅化, 单串文本绘制耗时被放大到数百毫秒级(见 §1.93)。
 * 扩到 256 槽, 同时把单槽 128x128 收到 64x64: 256*64*64 = 1 MB, 与原来 24 槽
 * 的 384 KB 同量级, 但命中率覆盖整屏。超宽字形仍由 ttf_canary 兜底不缓存。 */
#define TTF_CACHE_ITEMS 256
#define TTF_CACHE_W 64
#define TTF_CACHE_H 64
typedef struct {
    uint32_t c;
    uint16_t size;
    uint8_t face;
    uint8_t valid;
    uint8_t locked;  /* V0.13.6: 锁定槽不被环形替换 */
    uint8_t bitmap[TTF_CACHE_W * TTF_CACHE_H];
    int w, h, bx, by;
} ttf_cache_entry_t;
static ttf_cache_entry_t ttf_cache[TTF_CACHE_ITEMS];
static int ttf_cache_next = 0;
/* SB-15: 字形缓存锁。两核同时缺同一个字形会各自 find_slot 到同一槽、
 * 互相覆盖 bitmap，缓存里出现两个字形混在一起的结果。
 * 只锁槽位查找与填充记账，字形光栅化（慢）留在锁外。 */
static spinlock_t g_ttf_lock;



/* V0.13.6: 时钟字形锁定判定 (48px ASCII 数字/冒号) */
static int ttf_cache_should_lock(uint32_t cp, int size)
{
    if (size != 48) return 0;
    if (cp >= '0' && cp <= '9') return 1;
    if (cp == ':') return 1;
    return 0;
}

/* V0.13.6: 查找可替换槽 (优先非锁定; 全锁定则沿用旧槽) */
static int ttf_cache_find_slot(uint32_t cp, int size, int face)
{
    uint64_t tf = spinlock_lock_irqsave(&g_ttf_lock);
    int result = -1;   /* 单出口：所有分支只设结果，锁在末尾统一释放 */
    int victim = -1;
    for (int k = 0; k < TTF_CACHE_ITEMS; k++) {
        int ci = (ttf_cache_next + k) % TTF_CACHE_ITEMS;
        if (!ttf_cache[ci].valid) {
            ttf_cache_next = (ci + 1) % TTF_CACHE_ITEMS;
            result = ci;
            goto out;
        }
        if (!ttf_cache[ci].locked && victim < 0) victim = ci;
    }
    if (victim >= 0) {
        ttf_cache_next = (victim + 1) % TTF_CACHE_ITEMS;
        result = victim;
        goto out;
    }
    /* 全锁定: 逐字搜索同key槽 */
    for (int ci = 0; ci < TTF_CACHE_ITEMS; ci++) {
        if (ttf_cache[ci].valid && ttf_cache[ci].c == cp &&
            ttf_cache[ci].size == size && ttf_cache[ci].face == face) {
            result = ci;
            break;
        }
    }
out:
    spinlock_unlock_irqrestore(&g_ttf_lock, tf);
    return result;
}

static uint32_t gfx64_term_icon_color(uint32_t cp, uint32_t fallback);
static int gfx64_put_ttf(int x, int y, uint32_t cp, uint32_t color);

int gfx64_put_char(int x, int y, char c, uint32_t color)
{
    if (!gfx_initialized) return 8;

    /* 如果TrueType字体可用，使用TrueType渲染（带alpha混合） */
    if (gfx_use_ttf && ttf64_is_loaded()) {
        return gfx64_put_ttf(x, y, (uint32_t)(uint8_t)c, color);
    }
    /* 回退到8x16位图字体 */
    /* V0.55.1: c 是 char(最大 127), "c < 128" 恒真, 只保留可打印判定 */
    if (c > 0) {
        const uint8_t *glyph = font8x16[(uint8_t)c];
        for (int row = 0; row < 16; row++) {
            uint8_t bits = glyph[row];
            for (int col = 0; col < 8; col++) {
                if (bits & (0x80 >> col)) {
                    if ((uint32_t)(x + col) < gfx_width && (uint32_t)(y + row) < gfx_height) {
                        if (gfx_text_alpha >= 250) {
                            gfx64_put_pixel(x + col, y + row, color);
                        } else {
                            uint32_t bg = gfx64_get_pixel(x + col, y + row);
                            uint8_t fr = (color >> 16) & 0xFF, fg = (color >> 8) & 0xFF, fb = color & 0xFF;
                            uint8_t br = (bg >> 16) & 0xFF, bg_ = (bg >> 8) & 0xFF, bb = bg & 0xFF;
                            uint8_t r = (uint8_t)((fr * gfx_text_alpha + br * (255 - gfx_text_alpha)) / 255);
                            uint8_t g = (uint8_t)((fg * gfx_text_alpha + bg_ * (255 - gfx_text_alpha)) / 255);
                            uint8_t b = (uint8_t)((fb * gfx_text_alpha + bb * (255 - gfx_text_alpha)) / 255);
                            gfx64_put_pixel(x + col, y + row, (r << 16) | (g << 8) | b);
                        }
                    }
                }
            }
        }
    }
    return 8;
}

/* ---------- TTF 字符渲染（ASCII 与 CJK 统一入口, 带缓存） ---------- */
static int gfx64_put_ttf(int x, int y, uint32_t cp, uint32_t color)
{
    int w, h, bx, by;
    uint8_t *bm = 0;
    int face = gfx_font_face;
    if (face == GFX_FACE_TERM && cp >= 0xE000 && cp <= 0xF8FF)
        color = gfx64_term_icon_color(cp, color);
    for (int ci = 0; ci < TTF_CACHE_ITEMS; ci++) {
        if (ttf_cache[ci].valid && ttf_cache[ci].c == cp &&
            ttf_cache[ci].size == gfx_ttf_size && ttf_cache[ci].face == face) {
            bm = ttf_cache[ci].bitmap;
            w = ttf_cache[ci].w; h = ttf_cache[ci].h;
            bx = ttf_cache[ci].bx; by = ttf_cache[ci].by;
            break;
        }
    }
    if (!bm) {
        static uint8_t ttf_bitmap[TTF_CACHE_W * TTF_CACHE_H + 256];
        static volatile uint32_t ttf_canary = 0xDEADBEEF;
        int render_ok;
        if (face == GFX_FACE_TERM && ttf64_term_is_loaded()) {
            render_ok = ttf64_render_char_term(cp, gfx_ttf_size, ttf_bitmap, &w, &h, &bx, &by);
        } else if (cp < 128) {
            render_ok = ttf64_render_char(cp, gfx_ttf_size, ttf_bitmap, &w, &h, &bx, &by);
        } else {
            render_ok = ttf64_render_char_cjk(cp, gfx_ttf_size, ttf_bitmap, &w, &h, &bx, &by);
        }
        if (ttf_canary != 0xDEADBEEF) {
            extern void vga_puts(const char *s);
            extern void vga_put_hex(uint64_t val);
            vga_puts("[GFX64] TTF bitmap overflow! cp=");
            vga_put_hex(cp);
            vga_puts(" w="); vga_put_hex(w);
            vga_puts(" h="); vga_put_hex(h);
            vga_puts("\n");
            ttf_canary = 0xDEADBEEF;
        }
        /* 有些字形在 TTF 里有轮廓/宽度，但软栅格化后位图全零（例如复杂
         * 笔画在小字号下漏栅格）。这类“成功但空白”不能进缓存，必须走
         * 点阵兜底，否则候选项会显示成只有数字的空白。 */
        int has_ink = 0;
        if (render_ok == 0 && w > 0 && w <= TTF_CACHE_W && h > 0 && h <= TTF_CACHE_H) {
            for (int i = 0; i < w * h; i++) {
                if (ttf_bitmap[i]) { has_ink = 1; break; }
            }
        }
        if (has_ink) {
            int slot = ttf_cache_find_slot(cp, gfx_ttf_size, face);
            if (slot >= 0) {
                ttf_cache_entry_t *e = &ttf_cache[slot];
                e->c = cp;
                e->size = gfx_ttf_size;
                e->face = (uint8_t)face;
                e->w = w; e->h = h; e->bx = bx; e->by = by;
                e->locked = ttf_cache_should_lock(cp, gfx_ttf_size);
                for (int r = 0; r < h; r++) {
                    for (int cc = 0; cc < w; cc++) e->bitmap[r * TTF_CACHE_W + cc] = ttf_bitmap[r * w + cc];
                }
                e->valid = 1;
                bm = e->bitmap;
            }
        }
    }
    if (bm && w > 0 && w <= TTF_CACHE_W && h > 0 && h <= TTF_CACHE_H) {
        int baseline_y = y + gfx_ttf_ascent;
        for (int row = 0; row < h; row++) {
            for (int col = 0; col < w; col++) {
                uint8_t alpha = bm[row * TTF_CACHE_W + col];
                /* V0.13.8 S1: 软渲染 TTF 对比度增强 — 核心笔画(>=192)加实,
                 * 边缘(<=64)弱化, 中段拉伸: 消除小字号"发灰/笔画淡"的粗糙感 */
                if (alpha <= 64) alpha = (uint8_t)(alpha * 3 / 4);
                else if (alpha >= 192) alpha = 255;
                else alpha = (uint8_t)(128 + (alpha - 64) * 127 / 128);
                /* 锁屏溶解: 只影响调用方临时设置的全局 alpha; 默认 255 时是空操作。 */
                if (gfx_text_alpha != 255)
                    alpha = (uint8_t)((int)alpha * gfx_text_alpha / 255);
                if (alpha > 0) {
                    int px = x + bx + col;
                    int py = baseline_y - by + row;
                    if (px >= 0 && py >= 0 && (uint32_t)px < gfx_width && (uint32_t)py < gfx_height) {
                        if (alpha >= 240) {
                            gfx64_put_pixel(px, py, color);
                        } else {
                            uint32_t bg = gfx64_get_pixel(px, py);
                            uint8_t fr = (color >> 16) & 0xFF;
                            uint8_t fg = (color >> 8) & 0xFF;
                            uint8_t fb = color & 0xFF;
                            uint8_t br = (bg >> 16) & 0xFF;
                            uint8_t bg_ = (bg >> 8) & 0xFF;
                            uint8_t bb = bg & 0xFF;
                            uint8_t r = fr * alpha / 255 + br * (255 - alpha) / 255;
                            uint8_t g = fg * alpha / 255 + bg_ * (255 - alpha) / 255;
                            uint8_t b = fb * alpha / 255 + bb * (255 - alpha) / 255;
                            gfx64_put_pixel(px, py, (r << 16) | (g << 8) | b);
                        }
                    }
                }
            }
        }
        /* V0.13.8 P7: 用 hmtx advance 宽度（真实字距），替代位图宽+1。
         * 一致性保护: advance 至少覆盖字形右边缘+1px (bx可能为负, 用右缘= x+bx+w+1),
         * 与渲染定位同一取整规则, 避免小字号下字形重叠/间隙抖动 */
        extern int ttf64_get_char_advance(uint32_t ch, int pixel_size);
        extern int ttf64_get_cjk_advance(uint32_t ch, int pixel_size);
        int adv;
        if (face == GFX_FACE_TERM && ttf64_term_is_loaded()) {
            /* 终端严格使用 cell，不允许按字形右缘扩展。 */
            return ttf64_get_term_advance(cp, gfx_ttf_size);
        }
        adv = (cp < 128) ? ttf64_get_char_advance(cp, gfx_ttf_size)
                         : ttf64_get_cjk_advance(cp, gfx_ttf_size);
        int right_edge = bx + w + 1;
        if (adv < right_edge) adv = right_edge;
        return adv;
    }
    /* M0: TTF 子集缺字时，用 16x16 点阵兜底。
     * 输入法词库 1,985 字里 1,426 字不在 724 字 TTF 子集；没有这层回退，
     * 候选和正文会直接空白。TTF 仍是首选，点阵只负责“有字可显示”。 */
    if (cp >= 128 && cjk16_has(cp)) {
        int adv = cjk16_draw(cp, x, y, color, gfx_ttf_size);
        if (adv > 0) return adv;
    }
    /* CJK/ASCII 失败时的宽度兜底 */
    return (cp < 128) ? 8 : (gfx_ttf_size + 1);
}

/* UTF-8 解码：返回码点并推进指针 */
static uint32_t gfx64_utf8_next(const char **p)
{
    const uint8_t *s = (const uint8_t *)*p;
    uint32_t cp = s[0];
    if (cp < 0x80) { *p += 1; return cp; }
    if ((cp & 0xE0) == 0xC0 && s[1]) {
        cp = ((cp & 0x1F) << 6) | (s[1] & 0x3F);
        *p += 2; return cp;
    }
    if ((cp & 0xF0) == 0xE0 && s[1] && s[2]) {
        cp = ((cp & 0x0F) << 12) | ((s[1] & 0x3F) << 6) | (s[2] & 0x3F);
        *p += 3; return cp;
    }
    if ((cp & 0xF8) == 0xF0 && s[1] && s[2] && s[3]) {
        cp = ((cp & 0x07) << 18) | ((s[1] & 0x3F) << 12) | ((s[2] & 0x3F) << 6) | (s[3] & 0x3F);
        *p += 4; return cp;
    }
    *p += 1;
    return cp;
}

/* 设置TrueType字体大小 */
void gfx64_set_font_size(int size)
{
    if (size >= 8 && size <= 72) {
        gfx_ttf_size = size;
        /* 缓存ascent，避免渲染时重复调用浮点函数 */
        int descent, line_gap;
        ttf64_get_metrics(size, &gfx_ttf_ascent, &descent, &line_gap);
    }
}

/* 终端 face 切换。终端固定 cell，使用 hmtx 的真实 advance；不启用
 * gfx64_put_ttf 的 right_edge 扩展，否则等宽会被图标/斜体字破坏。 */
void gfx64_set_font_face(int face)
{
    if (face == GFX_FACE_TERM && !ttf64_term_is_loaded()) return;
    gfx_font_face = (face == GFX_FACE_TERM) ? GFX_FACE_TERM : GFX_FACE_UI;

    int descent, line_gap;
    if (gfx_font_face == GFX_FACE_TERM) {
        ttf64_get_term_metrics(gfx_ttf_size, &gfx_ttf_ascent, &descent, &line_gap);
    } else {
        ttf64_get_metrics(gfx_ttf_size, &gfx_ttf_ascent, &descent, &line_gap);
    }
}

int gfx64_get_font_face(void) { return gfx_font_face; }
int gfx64_term_font_available(void) { return ttf64_term_is_loaded(); }

/* 终端图标按码点上色。字体本身是单色轮廓，颜色由渲染侧决定；同一个
 * 码点在 UI face 下仍用调用方颜色，不受影响。 */
static uint32_t gfx64_term_icon_color(uint32_t cp, uint32_t fallback)
{
    if (cp >= 0xF07B && cp <= 0xF07E) return 0x00E8B45C; /* folder */
    if (cp == 0xF115) return 0x00E8B45C;                  /* folder-open */
    if (cp == 0xF15B || cp == 0xF15C || cp == 0xF0F6) return 0x0079B8FF; /* file */
    if (cp == 0xF121 || cp == 0xF126) return 0x0066D9EF; /* code */
    if (cp == 0xE0A0 || cp == 0xE0A1 || cp == 0xE0A2) return 0x00D98CFF; /* git */
    if (cp == 0xF00C || cp == 0xF14A || cp == 0xF058) return 0x007EE787; /* check */
    if (cp == 0xF00D || cp == 0xF057 || cp == 0xF071) return 0x00FF7B72; /* fail/warn */
    if (cp >= 0xE0B0 && cp <= 0xE0B7) return 0x005FD7C6;   /* powerline */
    if (cp >= 0xE000 && cp <= 0xF8FF) return 0x009CDCFE;   /* nerd default */
    return fallback;
}

/* 空格用真实 cell：OpenMono 12px 下 cell=7px，旧 size/2=6px 会累积错位。 */
static int gfx64_space_advance(void)
{
    if (!(gfx_use_ttf && ttf64_is_loaded())) return 8;
    if (gfx_font_face == GFX_FACE_TERM && ttf64_term_is_loaded())
        return ttf64_get_term_advance(' ', gfx_ttf_size);
    return gfx_ttf_size / 2;
}

/* 文本宽度: 与 gfx64_put_string 同一套 advance, 供锁屏/居中布局使用。 */
int gfx64_measure_text(const char *str, int size)
{
    if (!str || size <= 0) return 0;
    extern int ttf64_get_char_advance(uint32_t ch, int pixel_size);
    extern int ttf64_get_cjk_advance(uint32_t ch, int pixel_size);
    extern int ttf64_cjk_has(uint32_t ch);
    int w = 0;
    while (*str) {
        if (*str == '\n') { str++; continue; }
        if (*str == ' ') {
            if (gfx_font_face == GFX_FACE_TERM && ttf64_term_is_loaded())
                w += ttf64_get_term_advance(' ', size);
            else
                w += size / 2;
            str++;
            continue;
        }
        uint32_t cp = gfx64_utf8_next(&str);
        if (gfx_font_face == GFX_FACE_TERM && ttf64_term_is_loaded()) {
            if (ttf64_term_has(cp)) {
                w += ttf64_get_term_advance(cp, size);
            } else if (cjk16_has(cp)) {
                w += size;
            } else {
                w += size + 1;
            }
            continue;
        }
        if (cp >= 128) {
            if (ttf64_cjk_has(cp)) {
                w += ttf64_get_cjk_advance(cp, size);
            } else if (cjk16_has(cp)) {
                /* 与 cjk16_draw 使用同一方形 advance，避免测量和绘制错位。 */
                w += size;
            } else {
                w += ttf64_get_cjk_advance(cp, size);
            }
        } else {
            w += ttf64_get_char_advance(cp, size);
        }
    }
    return w;
}

/* 启用/禁用TrueType字体 */
void gfx64_enable_ttf(int enable)
{
    gfx_use_ttf = enable && ttf64_is_loaded();
}

/* 查询TrueType字体是否启用 */
int gfx64_is_ttf_enabled_probe_counter;
int gfx64_is_ttf_enabled(void)
{
    return gfx_use_ttf;
}

/* 绘制字符串 */
void gfx64_put_string(int x, int y, const char *str, uint32_t color)
{
    if (!gfx_initialized || !str) return;

    /* 保存中断状态并禁用中断，防止FPU状态被中断破坏
       使用pushfq/popfq而非简单cli/sti，避免嵌套时外层cli被内层sti破坏 */
    uint64_t rflags_save;
    __asm__ volatile("pushfq; popq %0" : "=r"(rflags_save));
    __asm__ volatile("cli");

    int cx = x;
    int line_height = gfx_use_ttf ? gfx_ttf_size + 2 : 16;
    while (*str) {
        if (*str == '\n') {
            cx = x;
            y += line_height;
            str++;
        } else if (*str == ' ') {
            /* 空格：终端用真实 cell，非终端维持半角宽度 */
            cx += gfx64_space_advance();
            str++;
        } else {
            /* UTF-8 解码（支持 CJK 3 字节序列） */
            uint32_t cp = gfx64_utf8_next(&str);
            int w;
            if (cp < 128) {
                w = gfx64_put_char(cx, y, (char)cp, color);
            } else if (gfx_use_ttf && ttf64_is_loaded()) {
                w = gfx64_put_ttf(cx, y, cp, color);
            } else if (cjk16_has(cp)) {
                /* 没有 TTF 时也尽量让 CJK 可读，而不是画占位框。 */
                w = cjk16_draw(cp, cx, y, color, gfx_use_ttf ? gfx_ttf_size : 16);
                if (w <= 0) w = 8;
            } else {
                /* 无TTF且点阵也无此字时 CJK 显示为占位宽度 */
                w = 8;
            }
            cx += w;
        }
    }

    /* 只在之前中断启用时才恢复sti */
    if (rflags_save & (1ULL << 9)) {
        __asm__ volatile("sti");
    }
}

/* 清屏 */
void gfx64_clear(uint32_t color)
{
    if (!gfx_initialized) return;
    gfx64_fill_rect(0, 0, gfx_width, gfx_height, color);
}

/* P2: 分辨率切换后前后台两块缓冲都按各自旧内容残留，必须先整屏清掉。
 * 后台固定 32bpp/width*4; 前台按扫描输出 bpp 和真实 pitch 清。
 * 16bpp 下不能再用 gfx_pitch/4 当后台行宽, 否则清错行。 */
void gfx64_clear_all(uint32_t color)
{
    if (!gfx_initialized) return;
    uint32_t solid = 0xFF000000u | (color & 0x00FFFFFFu);
    gfx64_clip_disable();
    if (back_buffer) {
        uint32_t *b = (uint32_t *)back_buffer;
        for (int y = 0; y < (int)gfx_height; y++) {
            uint32_t *row = b + (size_t)y * gfx_width;
            for (int x = 0; x < (int)gfx_width; x++) row[x] = solid;
        }
    }
    if (front_buffer) {
        int bpp = gfx_bpp;
        for (int y = 0; y < (int)gfx_height; y++) {
            uint8_t *row = front_buffer + (size_t)y * gfx_pitch;
            if (bpp == 32) {
                uint32_t *p = (uint32_t *)row;
                for (int x = 0; x < (int)gfx_width; x++) p[x] = solid;
            } else if (bpp == 24) {
                for (int x = 0; x < (int)gfx_width; x++) {
                    row[x * 3] = (uint8_t)(color & 0xFF);
                    row[x * 3 + 1] = (uint8_t)((color >> 8) & 0xFF);
                    row[x * 3 + 2] = (uint8_t)((color >> 16) & 0xFF);
                }
            } else if (bpp == 16) {
                uint16_t v = gfx64_pack_rgb565(color);
                uint16_t *p = (uint16_t *)row;
                for (int x = 0; x < (int)gfx_width; x++) p[x] = v;
            }
        }
    }
}

/* 获取图形信息 */
void gfx64_get_info(int *width, int *height, int *bpp)
{
    if (width) *width = gfx_width;
    if (height) *height = gfx_height;
    if (bpp) *bpp = gfx_bpp;
}

/* 获取宽度 */
int gfx64_get_width(void)
{
    return gfx_width;
}

/* 获取高度 */
int gfx64_get_height(void)
{
    return gfx_height;
}

/* 获取当前渲染目标指针（静态层渲染时为背景缓冲） */
uint8_t *gfx64_get_framebuffer(void)
{
    return gfx_target ? gfx_target : front_buffer;
}

/* 绘制矩形边框 */
void gfx64_draw_rect(int x, int y, int w, int h, uint32_t color)
{
    if (!gfx_initialized) return;
    /* 上边 */
    gfx64_fill_rect(x, y, w, 1, color);
    /* 下边 */
    gfx64_fill_rect(x, y + h - 1, w, 1, color);
    /* 左边 */
    gfx64_fill_rect(x, y, 1, h, color);
    /* 右边 */
    gfx64_fill_rect(x + w - 1, y, 1, h, color);
}

/* 圆角 AA 辅助：圆心(cx,cy)半径r，角区域 x∈[ax0,ax1] y∈[ay0,ay1]
 * fill_mode=1: 实心+外缘1-2px alpha混合；=0: 仅环带(描边)+边缘混合 */
static void rounded_corner_aa(int cx, int cy, int ax0, int ax1, int ay0, int ay1,
                              int r, uint32_t color, int fill_mode)
{
    /* V0.13.8 P5.1: SDF式圆角AA — 内部 (r-2)..r 与外部 r..(r+2) 对称渐变,
     * alpha = clamp(255 - |dist-r| * 128):
     *   - 内部 2px 由背景平滑过渡到纯色 (消除纯色到渐变的"方切")
     *   - 外部 2px 内衰减到 0 (消除旧 96 系数在 r+1..r+2 残留的半透明"灰突边")
     *   - 小半径(r=2~6)下过渡带更匀称, 低分辨率/放大观看不再显锯齿 */
    int r2 = r * r;
    /* V0.13.8 P5.1: 小半径自适应过渡带 — 小圆角(r<=6, 按钮/勾选/高亮块)
     * 在低分辨率/放大观看时加宽到 r+3 且系数 96 更柔, 避免"方切/突角";
     * 大圆角(r>=7, 窗口/卡片)用紧凑 r+2 + 128, 边缘干净 */
    int r2o = (r <= 6) ? (r + 3) * (r + 3) : (r + 2) * (r + 2);
    int r2i = (r > 2) ? (r - 2) * (r - 2) : 0;
    int ak = (r <= 6) ? 96 : 128;
    for (int dy = ay0; dy <= ay1; dy++) {
        for (int dx = ax0; dx <= ax1; dx++) {
            int d2 = dx * dx + dy * dy;
            if (fill_mode) {
                if (d2 <= r2i) { gfx64_put_pixel(cx + dx, cy + dy, color); continue; }
                if (d2 > r2o) continue;
            } else {
                if (d2 < r2i || d2 > r2o) continue;
                if (d2 <= r2) { gfx64_put_pixel(cx + dx, cy + dy, color); continue; }
            }
            /* 边缘 alpha：距圆边越远越透明 (内+外平滑, 128系数 2px 内收敛) */
            uint32_t dist = math64_isqrt((uint32_t)d2);
            int delta = (int)dist - r;
            int alpha = 255 - (delta < 0 ? -delta : delta) * ak;
            if (alpha < 0) alpha = 0;
            if (alpha > 255) alpha = 255;
            gfx64_blend_pixel(cx + dx, cy + dy, color, alpha);
        }
    }
}

/* 填充圆角矩形（V0.13.3 AA角） */
void gfx64_fill_rounded_rect(int x, int y, int w, int h, int radius, uint32_t color)
{
    /* P19.2: 统一到 vg64 矢量管线 (圆角路径 + 扫描线抗锯齿) */
    if (!gfx_initialized) return;
    vg_fill_round_rect(x, y, w, h, radius, color);
}

/* OBS-03: 圆角填充（圆方程 + 边缘 AA）
 * 与 gfx64_draw_rounded_rect 共用 rounded_corner_aa，填充与描边因此是同一条
 * 曲线 —— 窗口背景和它自己的边框不会各走各的。 */
void gfx64_fill_round_rect_aa(int x, int y, int w, int h, int radius, uint32_t color)
{
    if (!gfx_initialized) return;
    if (w <= 0 || h <= 0) return;
    if (radius < 0) radius = 0;
    if (radius > w / 2) radius = w / 2;
    if (radius > h / 2) radius = h / 2;
    if (radius == 0) { gfx64_fill_rect(x, y, w, h, color); return; }

    /* 中间竖条 + 左右两条 */
    gfx64_fill_rect(x + radius, y, w - 2 * radius, h, color);
    gfx64_fill_rect(x, y + radius, radius, h - 2 * radius, color);
    gfx64_fill_rect(x + w - radius, y + radius, radius, h - 2 * radius, color);

    /* 四角（以末像素坐标定位圆心，与描边保持一致） */
    rounded_corner_aa(x + radius,         y + radius,         -radius - 2, 0, -radius - 2, 0, radius, color, 1);
    rounded_corner_aa(x + w - 1 - radius, y + radius,         0, radius + 2, -radius - 2, 0, radius, color, 1);
    rounded_corner_aa(x + radius,         y + h - 1 - radius, -radius - 2, 0, 0, radius + 2, radius, color, 1);
    rounded_corner_aa(x + w - 1 - radius, y + h - 1 - radius, 0, radius + 2, 0, radius + 2, radius, color, 1);
}

/* 绘制圆角矩形边框（V0.13.3 AA角） */
void gfx64_draw_rounded_rect(int x, int y, int w, int h, int radius, uint32_t color)
{
    if (!gfx_initialized) return;
    if (radius < 0) radius = 0;
    if (radius > w / 2) radius = w / 2;
    if (radius > h / 2) radius = h / 2;

    /* 四条边 —— 矩形范围按 [x..x+W]、[y..y+H] 计（W/H 为末像素坐标），
     * 四角圆弧的圆心也落在同一套坐标上。之前直边用 h-1 而弧按 h 展开，
     * 底部两角会多出 1px 的直角凸起（表现为"弧外还留着一小块方角"），
     * 顶部两角则是接缝处出现缺口 —— 统一坐标后弧与直边首尾相接。 */
    int W = w - 1, H = h - 1;
    gfx64_fill_rect(x + radius, y,     W - 2 * radius, 1, color);
    gfx64_fill_rect(x + radius, y + H, W - 2 * radius, 1, color);
    gfx64_fill_rect(x,          y + radius, 1, H - 2 * radius, color);
    gfx64_fill_rect(x + W,      y + radius, 1, H - 2 * radius, color);

    /* 四角 AA 环带 */
    rounded_corner_aa(x + radius,     y + radius,     -radius - 2, 0, -radius - 2, 0, radius, color, 0);
    rounded_corner_aa(x + W - radius, y + radius,     0, radius + 2, -radius - 2, 0, radius, color, 0);
    rounded_corner_aa(x + radius,     y + H - radius, -radius - 2, 0, 0, radius + 2, radius, color, 0);
    rounded_corner_aa(x + W - radius, y + H - radius, 0, radius + 2, 0, radius + 2, radius, color, 0);
}

/* 毛玻璃效果：模糊指定区域并叠加半透明颜色 */
void gfx64_blur_region(int x, int y, int w, int h, int blur_radius, uint32_t overlay_color, int overlay_alpha)
{
    if (!gfx_initialized) return;
    if (blur_radius < 1) blur_radius = 1;

    /* 盒式模糊：对每个像素取周围blur_radius范围内的平均 */
    for (int py = y; py < y + h && (uint32_t)py < gfx_height; py++) {
        for (int px = x; px < x + w && (uint32_t)px < gfx_width; px++) {
            int r = 0, g = 0, b = 0, count = 0;
            for (int dy = -blur_radius; dy <= blur_radius; dy++) {
                for (int dx = -blur_radius; dx <= blur_radius; dx++) {
                    int sx = px + dx;
                    int sy = py + dy;
                    if (sx >= 0 && sy >= 0 && (uint32_t)sx < gfx_width && (uint32_t)sy < gfx_height) {
                        uint32_t c = gfx64_get_pixel(sx, sy);
                        r += (c >> 16) & 0xFF;
                        g += (c >> 8) & 0xFF;
                        b += c & 0xFF;
                        count++;
                    }
                }
            }
            if (count > 0) {
                r /= count; g /= count; b /= count;
            }
            /* 叠加半透明颜色 */
            if (overlay_alpha > 0) {
                int or_ = (overlay_color >> 16) & 0xFF;
                int og = (overlay_color >> 8) & 0xFF;
                int ob = overlay_color & 0xFF;
                r = (r * (255 - overlay_alpha) + or_ * overlay_alpha) / 255;
                g = (g * (255 - overlay_alpha) + og * overlay_alpha) / 255;
                b = (b * (255 - overlay_alpha) + ob * overlay_alpha) / 255;
            }
            gfx64_put_pixel(px, py, (r << 16) | (g << 8) | b);
        }
    }
}

/* 从bootloader传递的固定地址读取VBE信息 */
/* V0.13.60: 早期帧缓冲文本镜像激活(UEFI GOP 下 0xB8000 不可见, 启动日志画到 fb)
 * 在 vmm64_init 之后调用: 读 0x6000(GOP fb 信息, UEFI引导器写入) -> 映射 fb -> 激活 */
void early_fb_text_init_from_bootloader(void)
{
    /* VBE/GOP信息存储在0x6000: w(2)h(2)pitch(2)bpp(1) + fb(4) + fb_hi(4) */
    volatile uint16_t *v = (volatile uint16_t *)0x6000;

    /* 引导器交付了"活的加载界面": 这时把早期文本镜像关掉。
     * 否则内核的 [PCI64]/[APIC] 那几十行会直接打在加载屏上(实拍过: 半秒的
     * 日志叠层, 左下角还把进度条盖掉), 观感是"跳到内核就崩了一下"。
     * 关掉之后这些日志仍然完整地进串口, 诊断能力不丢。 */
    if (*(volatile uint32_t *)(0x6000 + 16) == HEPU_HOLD_SCREEN_MAGIC) {
        g_hold_bootscreen = 1;
        vga_puts("[GFX64] bootloader holds the boot screen, kernel text goes to serial only\n");
        return;
    }
    uint16_t w = v[0], h = v[1], pitch = v[2];
    uint8_t bpp = *(volatile uint8_t *)(0x6000 + 6);
    uint64_t fb = (uint64_t)*(volatile uint32_t *)(0x6000 + 8)
                | ((uint64_t)*(volatile uint32_t *)(0x6000 + 12) << 32);
    if (w == 0 || h == 0 || fb == 0) {
        vga_puts("[GFX64] early fb: no info\n");
        return;
    }
    #define PAGE_PRESENT 0x1
    #define PAGE_WRITE   0x2
    /* 映射帧缓冲到内核页表(identity, 可能 >256MB) */
    uint64_t fb_size = (uint64_t)h * pitch;
    uint64_t pml4_addr;
    asm volatile("mov %%cr3, %0" : "=r"(pml4_addr));
    extern int vmm64_map_page(uint64_t pml4_addr, uint64_t virt, uint64_t phys, uint64_t flags);
    for (uint64_t off = 0; off < fb_size; off += 4096) {
        vmm64_map_page(pml4_addr, (uint64_t)fb + off, (uint64_t)fb + off,
                       PAGE_PRESENT | PAGE_WRITE);
    }
    extern void early_fb_text_init(uint8_t *fb, int w, int h, int pitch, int bpp);
    early_fb_text_init((uint8_t *)(uint64_t)fb, w, h, pitch, bpp);
    vga_puts("[GFX64] early fb text mirror active: ");
    vga_put_hex(w);
    vga_puts("x");
    vga_put_hex(h);
    vga_puts("\n");
}

/* KERNEL_SCOPE §5-4: 把"显存在哪/多大/什么格式"交出去，用户态据此自己映射。
 * 注意这里只给**描述**，不给映射 —— 映射仍要内核批准，但"信息可得"是前提。 */
const fb_desc_t *gfx64_fb_desc(void)
{
    if (!gfx_width || !gfx_height) return 0;
    g_fb_desc.phys   = g_fb_phys;
    g_fb_desc.width  = (uint32_t)gfx_width;
    g_fb_desc.height = (uint32_t)gfx_height;
    g_fb_desc.pitch  = (uint32_t)gfx_pitch;
    g_fb_desc.bpp    = (uint32_t)gfx_bpp;
    g_fb_desc.format = (gfx_bpp == 32) ? FB_FORMAT_BGRX8888
                     : (gfx_bpp == 16) ? FB_FORMAT_RGB565
                     : (gfx_bpp == 24) ? FB_FORMAT_BGR888 : 0u;
    g_fb_desc.flags  = 0;
    if (back_buffer) {
        g_fb_desc.flags |= FB_DESC_FLAG_DOUBLE_BUFFERED;
        /* 双缓冲时 ACQUIRE/FLIP 操作的是后台缓冲, 它始终 32bpp 紧排。
         * 扫描输出 16bpp 时把这个事实显式告诉用户态, 避免拿 pitch=width*2
         * 去写 width*4 的后台缓冲。 */
        g_fb_desc.flags |= FB_DESC_FLAG_ACQUIRE_32BPP;
    }
    return &g_fb_desc;
}


/* ---- 64 位专用 bochs dispi 探测（只用于 QEMU 把 64 位桌面切到 1920x1080）----
 * 32 位有 kernel/gfx/bochs_dispi.c，但 64 位 Makefile 的图形边界守卫禁止引入
 * kernel/gfx 目录下的文件；这里按 64 位自己的硬件访问形态实现同样的一小段 dispi 逻辑。
 * 真机没有 bochs dispi（ID 不在 0xB0C0..0xB0C5）时返回非 0，调用方回退 VBE。 */
#define GFX64_DISPI_INDEX 0x01CE
#define GFX64_DISPI_DATA  0x01CF
#define GFX64_DISPI_ID      0x00
#define GFX64_DISPI_XRES    0x01
#define GFX64_DISPI_YRES    0x02
#define GFX64_DISPI_BPP     0x03
#define GFX64_DISPI_ENABLE  0x04
#define GFX64_DISPI_VIRT_W  0x06
#define GFX64_DISPI_VIRT_H  0x07
#define GFX64_DISPI_LFB     0x40

static inline void gfx64_dispi_outw(uint16_t port, uint16_t val)
{ __asm__ volatile ("outw %0, %1" : : "a"(val), "Nd"(port)); }
static inline uint16_t gfx64_dispi_inw(uint16_t port)
{ uint16_t v; __asm__ volatile ("inw %1, %0" : "=a"(v) : "Nd"(port)); return v; }
static inline void gfx64_dispi_outl(uint16_t port, uint32_t val)
{ __asm__ volatile ("outl %0, %1" : : "a"(val), "Nd"(port)); }
static inline uint32_t gfx64_dispi_inl(uint16_t port)
{ uint32_t v; __asm__ volatile ("inl %1, %0" : "=a"(v) : "Nd"(port)); return v; }

static void gfx64_dispi_write(uint16_t idx, uint16_t val)
{
    gfx64_dispi_outw(GFX64_DISPI_INDEX, idx);
    gfx64_dispi_outw(GFX64_DISPI_DATA, val);
}
static uint16_t gfx64_dispi_read(uint16_t idx)
{
    gfx64_dispi_outw(GFX64_DISPI_INDEX, idx);
    return gfx64_dispi_inw(GFX64_DISPI_DATA);
}
static uint32_t gfx64_dispi_pci_bar0(void)
{
    uint32_t addr = 0x80000000u | (2u << 11) | 0x10u;   /* bus0 dev2 fn0, offset 0x10 */
    gfx64_dispi_outl(0xCF8, addr);
    return gfx64_dispi_inl(0xCFC) & 0xFFFFFFF0u;
}

/* P2: 运行时模式表只做 Bochs VBE/dispi 真正支持的模式；没有 dispi 时
 * 返回 0，调用方必须退回 HEPBOOT.CFG + 重启，不允许伪造“可切换”。
 * M70: 模式来源改为引导器写在 0x6100 的固件模式表（stage2 VBE 探测 /
 * UEFI GOP 枚举），只有固件没给表时才用旧的 4 档兜底。 */
static const uint16_t gfx64_runtime_modes_fallback[4][2] = {
    {1024, 768}, {1280, 720}, {1600, 900}, {1920, 1080}
};

#define GFX64_BOOT_MODE_MAX 16
static uint16_t gfx64_boot_modes[GFX64_BOOT_MODE_MAX][2];
static int gfx64_boot_mode_n = 0;

/* 0x6100 布局(引导器写入，UEFI/stage2 一致): count(u32) + 每项 w(u32),h(u32) */
static void gfx64_load_boot_modes(void)
{
    volatile uint32_t *ml = (volatile uint32_t *)0x6100;
    uint32_t cnt = ml[0];
    if (cnt > GFX64_BOOT_MODE_MAX) cnt = 0;
    gfx64_boot_mode_n = 0;
    for (uint32_t i = 0; i < cnt; i++) {
        uint32_t w = ml[1 + i * 2], h = ml[2 + i * 2];
        if (w < 320 || w > 4096 || h < 200 || h > 2304) continue;
        gfx64_boot_modes[gfx64_boot_mode_n][0] = (uint16_t)w;
        gfx64_boot_modes[gfx64_boot_mode_n][1] = (uint16_t)h;
        gfx64_boot_mode_n++;
    }
    /* 去重 + 按面积从大到小排序：固件表按模式号列出，同一分辨率会出现
     * 多个 bpp 变体，UI 与 dispi 选档都只关心 w/h。 */
    for (int i = 0; i < gfx64_boot_mode_n; i++) {
        for (int j = i + 1; j < gfx64_boot_mode_n; ) {
            if (gfx64_boot_modes[j][0] == gfx64_boot_modes[i][0] &&
                gfx64_boot_modes[j][1] == gfx64_boot_modes[i][1]) {
                for (int k = j; k + 1 < gfx64_boot_mode_n; k++) {
                    gfx64_boot_modes[k][0] = gfx64_boot_modes[k + 1][0];
                    gfx64_boot_modes[k][1] = gfx64_boot_modes[k + 1][1];
                }
                gfx64_boot_mode_n--;
            } else {
                j++;
            }
        }
    }
    for (int i = 1; i < gfx64_boot_mode_n; i++) {
        uint16_t w = gfx64_boot_modes[i][0], h = gfx64_boot_modes[i][1];
        uint32_t a = (uint32_t)w * h;
        int j = i - 1;
        while (j >= 0 && (uint32_t)gfx64_boot_modes[j][0] * gfx64_boot_modes[j][1] < a) {
            gfx64_boot_modes[j + 1][0] = gfx64_boot_modes[j][0];
            gfx64_boot_modes[j + 1][1] = gfx64_boot_modes[j][1];
            j--;
        }
        gfx64_boot_modes[j + 1][0] = w;
        gfx64_boot_modes[j + 1][1] = h;
    }
    vga_puts("[GFX64] boot mode table: ");
    vga_put_hex((uint64_t)gfx64_boot_mode_n);
    vga_puts(" entries\n");
}

static int gfx64_mode_list_count(void)
{
    if (gfx64_boot_mode_n > 0) {
        /* 当前模式必须在列表里，否则 UI 里“当前档”点不亮 */
        int found = 0;
        for (int i = 0; i < gfx64_boot_mode_n; i++)
            if (gfx64_boot_modes[i][0] == gfx_width && gfx64_boot_modes[i][1] == gfx_height)
                found = 1;
        if (!found) {
            /* 表满时丢掉末尾（面积最小的一条）再插入，不能因为"满了"就让
             * 当前模式缺席 —— UEFI 的 16 格表就可能漏掉 1920×1080。 */
            if (gfx64_boot_mode_n >= GFX64_BOOT_MODE_MAX)
                gfx64_boot_mode_n = GFX64_BOOT_MODE_MAX - 1;
            for (int i = gfx64_boot_mode_n; i > 0; i--) {
                gfx64_boot_modes[i][0] = gfx64_boot_modes[i - 1][0];
                gfx64_boot_modes[i][1] = gfx64_boot_modes[i - 1][1];
            }
            gfx64_boot_modes[0][0] = gfx_width;
            gfx64_boot_modes[0][1] = gfx_height;
            gfx64_boot_mode_n++;
        }
        return gfx64_boot_mode_n;
    }
    return 4;
}

/* M70: 桌面显示页要显示当前色深，32 位内核没有这个符号，调用方按架构分支 */
int gfx64_present_bpp(void)
{
    return (int)gfx_bpp;
}

int gfx64_runtime_mode_count(void)
{
    uint16_t id = gfx64_dispi_read(GFX64_DISPI_ID);
    if (id < 0xB0C0 || id > 0xB0C5) return 0;
    return gfx64_mode_list_count();
}

int gfx64_runtime_mode_at(int idx, int *out_w, int *out_h)
{
    int n = gfx64_runtime_mode_count();
    if (n == 0 || idx < 0 || idx >= n) return -1;
    if (gfx64_boot_mode_n > 0) {
        if (out_w) *out_w = gfx64_boot_modes[idx][0];
        if (out_h) *out_h = gfx64_boot_modes[idx][1];
    } else {
        if (out_w) *out_w = gfx64_runtime_modes_fallback[idx][0];
        if (out_h) *out_h = gfx64_runtime_modes_fallback[idx][1];
    }
    return 0;
}

static int gfx64_dispi_apply(uint16_t w, uint16_t h)
{
    gfx64_dispi_write(GFX64_DISPI_ENABLE, 0);
    gfx64_dispi_write(GFX64_DISPI_XRES, w);
    gfx64_dispi_write(GFX64_DISPI_YRES, h);
    gfx64_dispi_write(GFX64_DISPI_BPP, 32);
    gfx64_dispi_write(GFX64_DISPI_VIRT_W, w);
    gfx64_dispi_write(GFX64_DISPI_VIRT_H, h);
    gfx64_dispi_write(GFX64_DISPI_ENABLE, 1 | GFX64_DISPI_LFB);
    return (gfx64_dispi_read(GFX64_DISPI_XRES) == w &&
            gfx64_dispi_read(GFX64_DISPI_YRES) == h &&
            gfx64_dispi_read(GFX64_DISPI_BPP) == 32 &&
            (gfx64_dispi_read(GFX64_DISPI_ENABLE) & 1)) ? 0 : -1;
}

static int gfx64_lfb_map_cover(uint64_t phys, uint64_t bytes);

/* 运行时切换：只在 dispi 可用、目标模式在表内、LFB BAR 不变时执行。
 * 成功后原地更新 gfx_fb_info，桌面层再通过 hpdesk_apply_screen_size()
 * 调整逻辑屏幕与窗口；失败必须恢复到切换前的模式。 */
int gfx64_switch_runtime_mode(int w, int h)
{
    int n = gfx64_runtime_mode_count();
    if (n == 0) return -1;
    int valid = 0;
    for (int i = 0; i < n; i++) {
        int mw = 0, mh = 0;
        if (gfx64_runtime_mode_at(i, &mw, &mh) == 0 && mw == w && mh == h) { valid = 1; break; }
    }
    if (!valid) return -2;
    if (w == (int)gfx_width && h == (int)gfx_height) return 0;

    int old_w = (int)gfx_width, old_h = (int)gfx_height;
    int old_pitch = (int)gfx_pitch;
    uint64_t old_fb = g_fb_phys;

    /* 事务式准备后台缓冲：先分配目标尺寸连续页但不换当前缓冲；硬件切换
     * 失败时直接丢弃，避免回滚到旧模式却留下新尺寸（可能更小）的缓冲。 */
    back_buf_plan_t plan;
    if (back_buf_plan_prepare(w, h, &plan) != 0) return -5;
    if (gfx64_dispi_apply((uint16_t)w, (uint16_t)h) != 0) {
        gfx64_dispi_apply((uint16_t)old_w, (uint16_t)old_h);
        back_buf_plan_discard(&plan);
        return -3;
    }
    uint32_t bar0 = gfx64_dispi_pci_bar0();
    if (!bar0 || bar0 == 0xFFFFFFF0u || (uint64_t)bar0 != old_fb) {
        gfx64_dispi_apply((uint16_t)old_w, (uint16_t)old_h);
        back_buf_plan_discard(&plan);
        return -4;
    }
    /* LFB 的页表映射在 init 时按当时的 h*pitch 建的；运行中切到更大的
     * 模式（1080p→4K）必须把新增的显存页补进内核页表，否则写 LFB
     * 偏移 8.3MB 之后就是 PTE=0 的页故障。 */
    {
        uint64_t fb_size = (uint64_t)w * (uint64_t)h * 4ULL;
        uint64_t old_size = (uint64_t)old_h * (uint64_t)old_pitch;
        uint64_t map_from = old_size & ~0xFFFULL;
        uint64_t mapped = fb_size > map_from ? (fb_size - map_from + 4095) / 4096 : 0;
        int failed = gfx64_lfb_map_cover((uint64_t)bar0, fb_size) != 0;
        {
            extern void serial_puts(uint16_t, const char *);
            extern void serial_puthex(uint16_t, uint32_t);
            serial_puts(0x3F8, "[GFX64] lfb map pages=");
            serial_puthex(0x3F8, (uint32_t)mapped);
            serial_puts(0x3F8, " fail=");
            serial_puthex(0x3F8, (uint32_t)failed);
            serial_puts(0x3F8, "\n");
        }
        if (failed) {
            gfx64_dispi_apply((uint16_t)old_w, (uint16_t)old_h);
            back_buf_plan_discard(&plan);
            return -6;
        }
    }
    g_fb_phys = (uint64_t)bar0;
    /* 扩容时先提交新缓冲再更新几何；缩小时先更新几何（旧大缓冲仍够用）
     * 再提交新缓冲。两种方向都不会出现“新几何配过小缓冲”的窗口。 */
    if (plan.owned && plan.pages > back_buf_pages) {
        back_buf_plan_commit(&plan, w, h);
        gfx64_set_mode(w, h, w * 4, 32, (uint8_t *)(uintptr_t)bar0);
    } else {
        gfx64_set_mode(w, h, w * 4, 32, (uint8_t *)(uintptr_t)bar0);
        back_buf_plan_commit(&plan, w, h);
    }
    vga_puts("[GFX64] runtime mode ");
    vga_put_hex((uint64_t)w); vga_puts("x"); vga_put_hex((uint64_t)h);
    vga_puts(" pitch="); vga_put_hex((uint64_t)(w * 4)); vga_puts("\n");
    return 0;
}

static int gfx64_dispi_try_mode(uint16_t w, uint16_t h,
                                uint16_t *out_w, uint16_t *out_h,
                                uint8_t *out_bpp, uint64_t *out_fb)
{
    uint16_t id = gfx64_dispi_read(GFX64_DISPI_ID);
    if (id < 0xB0C0 || id > 0xB0C5) return -1;   /* 非 bochs dispi，真机回退 */

    gfx64_dispi_write(GFX64_DISPI_ENABLE, 0);
    gfx64_dispi_write(GFX64_DISPI_XRES, w);
    gfx64_dispi_write(GFX64_DISPI_YRES, h);
    gfx64_dispi_write(GFX64_DISPI_BPP, 32);
    gfx64_dispi_write(GFX64_DISPI_VIRT_W, w);
    gfx64_dispi_write(GFX64_DISPI_VIRT_H, h);
    gfx64_dispi_write(GFX64_DISPI_ENABLE, 1 | GFX64_DISPI_LFB);

    if (gfx64_dispi_read(GFX64_DISPI_XRES) != w ||
        gfx64_dispi_read(GFX64_DISPI_YRES) != h ||
        gfx64_dispi_read(GFX64_DISPI_BPP)  != 32 ||
        !(gfx64_dispi_read(GFX64_DISPI_ENABLE) & 1))
        return -2;

    uint32_t bar0 = gfx64_dispi_pci_bar0();
    if (!bar0 || bar0 == 0xFFFFFFF0u) return -3;

    *out_w = w; *out_h = h; *out_bpp = 32; *out_fb = (uint64_t)bar0;
    return 0;
}

/* ---- M2-03: 运行时改模式（给 Linux fbdev FBIOPUT_VSCREENINFO 用）----
 *
 * 只支持 32bpp：bochs dispi 的切换代码固定 32bpp，桌面与用户态的映射也按
 * 32bpp 算；给 16/24bpp 留个"接受但不动"的假象只会在后面变成步长错乱。
 *
 * 只保留一层"切之前"的几何：fb 同一时刻只有一个前台 owner（§5-4 附），
 * 多层栈没有意义。restore 成功后 valid 清零，重复调用是空操作。
 */
/* 把 [phys, phys+bytes) 补进内核页表（identity，可写）。已经映射过的不重做，
 * 只追加 g_lfb_map_bytes 之后的部分。缩小模式不需要动页表。 */
static int gfx64_lfb_map_cover(uint64_t phys, uint64_t bytes)
{
    extern int vmm64_map_page(uint64_t pml4_addr, uint64_t virt, uint64_t phys, uint64_t flags);
    uint64_t need = (bytes + 0xFFFULL) & ~0xFFFULL;
    if (need <= g_lfb_map_bytes) return 0;
    uint64_t pml4_addr;
    asm volatile("mov %%cr3, %0" : "=r"(pml4_addr));
    for (uint64_t off = g_lfb_map_bytes; off < need; off += 4096) {
        if (vmm64_map_page(pml4_addr, phys + off, phys + off, 0x1 | 0x2) != 0)
            return -1;
        /* 只推进已确认映射成功的前缀：失败回滚后旧模式仍落在已映射范围内。 */
        g_lfb_map_bytes = off + 4096;
    }
    return 0;
}

static struct {
    uint32_t w, h, pitch, bpp;
    uint64_t phys;
    int      valid;
} g_fb_mode_saved;

int gfx64_fb_mode_switched(void) { return g_fb_mode_saved.valid; }

/* 清整屏。fb 已归用户态时也允许调用 —— 这是内核替它清场，不是"第二个写者"。 */
void gfx64_fb_clear(uint32_t color)
{
    uint8_t *fb = front_buffer;
    if (!fb || !gfx_pitch || !gfx_height) return;
    if (gfx_bpp == 32) {
        uint32_t *p = (uint32_t *)fb;
        uint64_t n = (uint64_t)(gfx_pitch / 4u) * gfx_height;
        for (uint64_t i = 0; i < n; i++) p[i] = color;
    } else if (gfx_bpp == 16) {
        uint16_t *p = (uint16_t *)fb;
        uint64_t n = (uint64_t)(gfx_pitch / 2u) * gfx_height;
        for (uint64_t i = 0; i < n; i++) p[i] = (uint16_t)color;
    } else if (gfx_bpp == 24) {
        uint64_t n = (uint64_t)gfx_pitch * gfx_height;
        for (uint64_t i = 0; i < n; i += 3) {
            fb[i] = (uint8_t)(color & 0xFF);
            fb[i + 1] = (uint8_t)((color >> 8) & 0xFF);
            fb[i + 2] = (uint8_t)((color >> 16) & 0xFF);
        }
    }
}

/* 返回值：0 = 已经是目标模式或切换成功；-1 = 该后端不支持或资源不足（调用方回 EINVAL）。 */
int gfx64_fb_mode_set(uint32_t w, uint32_t h, uint32_t bpp)
{
    if (bpp != 32 || gfx_bpp != 32) return -1;
    if (w < 320 || w > 4096 || h < 200 || h > 2304) return -1;
    if (w == gfx_width && h == gfx_height) return 0;

    uint32_t old_w = gfx_width, old_h = gfx_height;
    back_buf_plan_t plan;
    /* 先准备目标尺寸后台缓冲，分配失败时硬件模式完全未动。 */
    if (back_buf_plan_prepare((int)w, (int)h, &plan) != 0) return -1;

    uint16_t ow = 0, oh = 0;
    uint8_t  obpp = 0;
    uint64_t ofb = 0;
    if (gfx64_dispi_try_mode((uint16_t)w, (uint16_t)h, &ow, &oh, &obpp, &ofb) != 0) {
        uint16_t rw = 0, rh = 0; uint8_t rb = 0; uint64_t rf = 0;
        (void)gfx64_dispi_try_mode((uint16_t)old_w, (uint16_t)old_h, &rw, &rh, &rb, &rf);
        back_buf_plan_discard(&plan);
        return -1;
    }
    if (gfx64_lfb_map_cover(ofb, (uint64_t)ow * oh * 4ULL) != 0) {
        uint16_t rw = 0, rh = 0; uint8_t rb = 0; uint64_t rf = 0;
        (void)gfx64_dispi_try_mode((uint16_t)old_w, (uint16_t)old_h, &rw, &rh, &rb, &rf);
        back_buf_plan_discard(&plan);
        return -1;
    }

    if (!g_fb_mode_saved.valid) {
        g_fb_mode_saved.w     = old_w;
        g_fb_mode_saved.h     = old_h;
        g_fb_mode_saved.pitch = gfx_pitch;
        g_fb_mode_saved.bpp   = gfx_bpp;
        g_fb_mode_saved.phys  = g_fb_phys;
        g_fb_mode_saved.valid = 1;
    }
    g_fb_phys = ofb;
    if (plan.owned && plan.pages > back_buf_pages) {
        back_buf_plan_commit(&plan, (int)ow, (int)oh);
        gfx64_set_mode(ow, oh, (int)ow * 4, 32, (uint8_t *)(uintptr_t)ofb);
    } else {
        gfx64_set_mode(ow, oh, (int)ow * 4, 32, (uint8_t *)(uintptr_t)ofb);
        back_buf_plan_commit(&plan, (int)ow, (int)oh);
    }
    gfx64_fb_clear(0);
    return 0;
}

int gfx64_fb_mode_restore(void)
{
    if (!g_fb_mode_saved.valid) return 0;

    uint32_t cur_w = gfx_width, cur_h = gfx_height;
    back_buf_plan_t plan;
    /* 恢复前同样先准备原模式所需后台缓冲；失败保持 valid=1 供下次退出重试。 */
    if (back_buf_plan_prepare((int)g_fb_mode_saved.w, (int)g_fb_mode_saved.h, &plan) != 0)
        return -1;

    uint16_t ow = 0, oh = 0;
    uint8_t  obpp = 0;
    uint64_t ofb = 0;
    if (gfx64_dispi_try_mode((uint16_t)g_fb_mode_saved.w, (uint16_t)g_fb_mode_saved.h,
                             &ow, &oh, &obpp, &ofb) != 0) {
        back_buf_plan_discard(&plan);
        /* 切不回去就保持 valid：下一次 owner 退出还会再试，别把原模式弄丢。 */
        return -1;
    }
    if (gfx64_lfb_map_cover(ofb, (uint64_t)ow * oh * 4ULL) != 0) {
        uint16_t rw = 0, rh = 0; uint8_t rb = 0; uint64_t rf = 0;
        (void)gfx64_dispi_try_mode((uint16_t)cur_w, (uint16_t)cur_h, &rw, &rh, &rb, &rf);
        back_buf_plan_discard(&plan);
        return -1;
    }
    g_fb_phys = ofb;
    if (plan.owned && plan.pages > back_buf_pages) {
        back_buf_plan_commit(&plan, (int)ow, (int)oh);
        gfx64_set_mode(ow, oh, (int)ow * 4, 32, (uint8_t *)(uintptr_t)ofb);
    } else {
        gfx64_set_mode(ow, oh, (int)ow * 4, 32, (uint8_t *)(uintptr_t)ofb);
        back_buf_plan_commit(&plan, (int)ow, (int)oh);
    }
    gfx64_fb_clear(0);
    g_fb_mode_saved.valid = 0;
    return 0;
}

int gfx64_init_from_bootloader(void)
{
    uint16_t width = 0, height = 0, pitch = 0;
    uint8_t bpp = 0;
    uint64_t fb = 0;

    /* M2-10: 内核 boot 已初始化过图形子系统时, desktop64 二次调用直接复用。
     * 重复 init 会重新映射 LFB、重读两个字体文件并重新解析 TTF。 */
    if (gfx_initialized && gfx_fb_info.width && gfx_fb_info.height &&
        gfx_fb_info.framebuffer) {
        return 0;
    }

    /* 默认沿用固件/引导器已经设置好的显示模式，不再无条件强切 1920x1080。
     * Limbo 的 Android SDL 表面在 QEMU 切到 1080p 后会连续报
     * NO_BUFFER_AVAILABLE，画面变黑；同时 1024x768 面板被硬拉成 1080p
     * 也只会多耗内存和合成时间。1080p 仍可在 Settings -> Display 里手动切。
     * 只有固件模式缺失或低于 1024x768 时才用 bochs dispi 补到 1024x768。 */
    volatile uint16_t *vbe_info = (volatile uint16_t *)0x6000;
    int hold = (*(volatile uint32_t *)(0x6000 + 16) == 0x484C4459u);
    width  = vbe_info[0];
    height = vbe_info[1];
    pitch  = vbe_info[2];
    bpp    = *(volatile uint8_t *)(0x6000 + 6);
    fb     = (uint64_t)*(volatile uint32_t *)(0x6000 + 8)
           | ((uint64_t)*(volatile uint32_t *)(0x6000 + 12) << 32);

    gfx64_load_boot_modes();
    if (hold && width && height && fb) {
        vga_puts("[GFX64] preserving bootloader mode ");
        vga_put_hex(width); vga_puts("x"); vga_put_hex(height);
        vga_puts(" (no mode set, loading screen stays)\n");
    } else if (width == 0 || height == 0 || fb == 0 ||
               width < 1024 || height < 768 || bpp != 32) {
        /* 固件没给可用模式，或模式太小：补到 1024x768 即可，不追 1080p。 */
        if (gfx64_dispi_try_mode(1024, 768, &width, &height, &bpp, &fb) == 0) {
            pitch = (uint16_t)(width * 4u);
            vga_puts("[GFX64] bochs dispi ");
            vga_put_hex((uint64_t)width); vga_puts("x"); vga_put_hex((uint64_t)height);
            vga_puts("x32\n");
        }
    } else {
        vga_puts("[GFX64] keeping bootloader mode ");
        vga_put_hex(width); vga_puts("x"); vga_put_hex(height);
        vga_puts("\n");
    }
    if (width == 0 || height == 0 || fb == 0) {
        /* VBE/GOP信息存储在0x6000: w(2)h(2)pitch(2)bpp(1) + fb(4) + fb_hi(4) */
        width  = vbe_info[0];
        height = vbe_info[1];
        pitch  = vbe_info[2];
        bpp    = *(volatile uint8_t *)(0x6000 + 6);
        fb     = (uint64_t)*(volatile uint32_t *)(0x6000 + 8)
               | ((uint64_t)*(volatile uint32_t *)(0x6000 + 12) << 32);
    }

    g_fb_phys = fb;   /* §5-4: 记物理基址（映射前），供 fb_desc 交给用户态 */

    if (width == 0 || height == 0 || fb == 0) {
        vga_puts("[GFX64] No VBE info from bootloader\n");
        return -1;
    }

    /* 映射帧缓冲到内核页表（VMM重建页表后stage2的映射丢失） */
    uint64_t fb_size = (uint64_t)height * pitch;
    uint64_t pml4_addr;
    asm volatile("mov %%cr3, %0" : "=r"(pml4_addr));
    extern int vmm64_map_page_local(uint64_t pml4_addr, uint64_t virt, uint64_t phys, uint64_t flags);
    extern void vmm64_flush_tlb_others(uint64_t virt);
    #define PAGE_PRESENT 0x1
    #define PAGE_WRITE   0x2
    /* 连续映射整块 LFB: 逐页 vmm64_map_page 会每页发一次跨核 TLB shootdown
     * IPI（768 页 = 768 次同步 IPI，TCG 2 vCPU 下实测能吃掉数亿 cycles）。
     * 这里先用 local 版本建 PTE，最后统一一次全表 shootdown。 */
    for (uint64_t off = 0; off < fb_size; off += 4096) {
        if (vmm64_map_page_local(pml4_addr, (uint64_t)fb + off, (uint64_t)fb + off,
                                 PAGE_PRESENT | PAGE_WRITE) != 0) {
            vga_puts("[GFX64] LFB page map failed\n");
            break;
        }
    }
    vmm64_flush_tlb_others(0);
    g_lfb_map_bytes = (fb_size + 0xFFFULL) & ~0xFFFULL;

    gfx64_set_mode(width, height, pitch, bpp, (uint8_t *)(uint64_t)fb);
    return gfx64_init();
}

/* 初始化图形子系统（使用VBE信息） */
int gfx64_init(void)
{
    spinlock_init(&g_gfx_lock);
    spinlock_init(&g_ttf_lock);
    vga_puts("[GFX64] Initializing graphics subsystem...\n");

    /* 默认使用VBE 1024x768x32（由bootloader设置） */
    /* 如果bootloader没有设置，使用VGA文本模式 */
    if (!gfx_initialized) {
        vga_puts("[GFX64] No VBE mode set, using text mode\n");
        return -1;
    }

    /* P2: 字体从 rootfs /fonts 读取，不再编入 64 位内核。
     * 两个缓冲必须是静态的：ttf64 只保存指针，不能指向栈或临时堆。 */
    static uint8_t font_default_buf[64 * 1024];
    static uint8_t font_cjk_buf[400 * 1024];
    extern int ext2_64_read_file(const char *path, uint8_t *buffer, uint32_t max_size);
    extern int ttf64_init(const uint8_t *data, uint32_t size);
    extern int ttf64_init_cjk(const uint8_t *data, uint32_t size);

    extern int ext2_64_read_contig(const char *path, uint32_t offset,
                                   uint32_t size, uint8_t *buffer);
    /* M2-10d: 字体文件在 rootfs 里通常物理连续；用批量 PIO 整段读（失败回退
     * 逐块读）。启动期字体 43KB+119KB，逐 1KB 块 PIO 合计约 54M cycles。 */
    int n = ext2_64_read_contig("/fonts/DejaVuSans-Subset.ttf", 0,
                                (uint32_t)sizeof(font_default_buf), font_default_buf);
    if (n <= 0) {
        n = ext2_64_read_file("/fonts/DejaVuSans-Subset.ttf",
                              font_default_buf, sizeof(font_default_buf));
    }
    if (n > 0 && ttf64_init(font_default_buf, (uint32_t)n) == 0) {
        vga_puts("[GFX64] TrueType font loaded from /fonts/DejaVuSans-Subset.ttf\n");
        gfx_use_ttf = 1;
    } else {
        vga_puts("[GFX64] TrueType font missing, using bitmap\n");
        gfx_use_ttf = 0;
    }

    n = ext2_64_read_contig("/fonts/DroidSansFallback-Subset.ttf", 0,
                            (uint32_t)sizeof(font_cjk_buf), font_cjk_buf);
    if (n <= 0) {
        n = ext2_64_read_file("/fonts/DroidSansFallback-Subset.ttf",
                              font_cjk_buf, sizeof(font_cjk_buf));
    }
    if (n <= 0) {
        vga_puts("[GFX64] CJK font missing (read failed)\n");
    } else if (ttf64_init_cjk(font_cjk_buf, (uint32_t)n) != 0) {
        vga_puts("[GFX64] CJK font parse failed\n");
    } else {
        vga_puts("[GFX64] CJK font loaded from /fonts/DroidSansFallback-Subset.ttf\n");
    }

    if (g_hold_bootscreen) {
        /* 引导器画着的加载屏还在屏幕上, 保留它而不是清成纯色。
         * 这里清屏会让用户在整个内核初始化期间只看到 LD_BG 深色块，
         * 把 100% 的加载屏变成"黑屏等待"。早期 fb 文本镜像已关闭，
         * 内核日志只进串口，不会盖到这块画面上。 */
        vga_puts("[GFX64] holding bootloader screen (preserved)\n");
    } else {
        /* 清屏为深蓝色 */
        gfx64_clear(0x000080);

        /* 绘制标题（M2-10d: 这两行只是启动自检提示，强制用 8x16 位图绘制；
         * 此时 TTF 字号未设置且冷缓存逐字光栅化，两行在 TCG 下实测 ~70M cycles）。
         * 桌面初始化前仅短暂可见，不改变桌面字体。 */
        int ttf_save = gfx_use_ttf;
        gfx_use_ttf = 0;
        gfx64_put_string(10, 10, "HepuOS 64-bit Graphics", 0xFFFFFF);
        gfx64_put_string(10, 30, "VBE Linear Framebuffer", 0x00FF00);
        gfx_use_ttf = ttf_save;
    }

    vga_puts("[OK] Graphics initialized\n");
    return 0;
}

/* ============================================================================
 * 矢量图元扩展（V0.13.1）
 * 直线 / 圆 / 弧 / 椭圆 / 多边形 / 贝塞尔 / 抗锯齿 / alpha 混合
 * 全部使用整数与定点运算，不依赖 FPU
 * ========================================================================== */

/* ---------- 像素 alpha 混合（source-over） ---------- */
void gfx64_blend_pixel(int x, int y, uint32_t fg, int alpha)
{
    if (!gfx_initialized) return;
    if (g_clip_on && (x < g_clip_x0 || y < g_clip_y0 || x >= g_clip_x1 || y >= g_clip_y1)) return;
    if (alpha <= 0) return;

    /* surface 模式: 自己在缓冲内读写。注意不能再调 put_pixel —— 那会重复减 origin。 */
    if (g_rt_buf) {
        x -= g_rt_ox;
        y -= g_rt_oy;
        if (x < 0 || y < 0 || x >= g_rt_w || y >= g_rt_h) return;
        uint32_t *p = (uint32_t *)g_rt_buf + y * gfx64_cur_pitch32() + x;
        if (alpha >= 255) { *p = 0xFF000000u | (fg & 0x00FFFFFFu); return; }
        uint32_t bg = *p;
        int fa = alpha;
        int ba = 255 - alpha;
        uint8_t r = (uint8_t)((((fg >> 16) & 0xFF) * fa + ((bg >> 16) & 0xFF) * ba) >> 8);
        uint8_t g = (uint8_t)((((fg >> 8) & 0xFF) * fa + ((bg >> 8) & 0xFF) * ba) >> 8);
        uint8_t b = (uint8_t)(((fg & 0xFF) * fa + (bg & 0xFF) * ba) >> 8);
        *p = 0xFF000000u | ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
        return;
    }

    if (x < 0 || y < 0 || (uint32_t)x >= gfx_width || (uint32_t)y >= gfx_height) return;
    if (alpha >= 255) { gfx64_put_pixel(x, y, fg); return; }

    uint32_t bg = gfx64_get_pixel(x, y);
    int fa = alpha;
    int ba = 255 - alpha;
    uint8_t r = (uint8_t)((((fg >> 16) & 0xFF) * fa + ((bg >> 16) & 0xFF) * ba) >> 8);
    uint8_t g = (uint8_t)((((fg >> 8) & 0xFF) * fa + ((bg >> 8) & 0xFF) * ba) >> 8);
    uint8_t b = (uint8_t)(((fg & 0xFF) * fa + (bg & 0xFF) * ba) >> 8);
    gfx64_put_pixel(x, y, (r << 16) | (g << 8) | b);
}

/* ---------- 半透明矩形 ---------- */
void gfx64_fill_rect_alpha(int x, int y, int w, int h, uint32_t color, int alpha)
{
    if (!gfx_initialized) return;
    for (int j = y; j < y + h && (uint32_t)j < gfx_height; j++) {
        for (int i = x; i < x + w && (uint32_t)i < gfx_width; i++) {
            gfx64_blend_pixel(i, j, color, alpha);
        }
    }
}

/* ---------- 直线（Bresenham） ---------- */
void gfx64_draw_line(int x0, int y0, int x1, int y1, uint32_t color)
{
    if (!gfx_initialized) return;
    int dx = math64_abs(x1 - x0);
    int dy = -math64_abs(y1 - y0);
    int sx = x0 < x1 ? 1 : -1;
    int sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    while (1) {
        gfx64_put_pixel(x0, y0, color);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

/* ---------- 抗锯齿直线（Wu 算法） ---------- */
static void plot_aa(int x, int y, uint32_t color, int alpha)
{
    if (alpha <= 0) return;
    if (alpha > 255) alpha = 255;
    gfx64_blend_pixel(x, y, color, alpha);
}

void gfx64_draw_line_aa(int x0, int y0, int x1, int y1, uint32_t color)
{
    if (!gfx_initialized) return;
    int steep = math64_abs(y1 - y0) > math64_abs(x1 - x0);
    if (steep) {
        int t; t = x0; x0 = y0; y0 = t;
        t = x1; x1 = y1; y1 = t;
    }
    if (x0 > x1) {
        int t; t = x0; x0 = x1; x1 = t;
        t = y0; y0 = y1; y1 = t;
    }
    int dx = x1 - x0;
    int dy = y1 - y0;
    if (dx == 0) dx = 1;
    int gradient = (dy << 16) / dx;  /* 16.16 斜率 */
    int y = y0;
    for (int x = x0; x <= x1; x++) {
        int y_int = y >> 16;
        int frac = y & 0xFFFF;
        int alpha = (frac >> 8) & 0xFF;
        int ialpha = 255 - alpha;
        if (steep) {
            plot_aa(y_int, x, color, ialpha);
            plot_aa(y_int + 1, x, color, alpha);
        } else {
            plot_aa(x, y_int, color, ialpha);
            plot_aa(x, y_int + 1, color, alpha);
        }
        y += gradient;
    }
}

/* ---------- 圆（中点算法） ---------- */
void gfx64_draw_circle(int cx, int cy, int r, uint32_t color)
{
    if (!gfx_initialized || r < 0) return;
    int x = r, y = 0;
    int err = 1 - r;
    while (x >= y) {
        gfx64_put_pixel(cx + x, cy + y, color);
        gfx64_put_pixel(cx - x, cy + y, color);
        gfx64_put_pixel(cx + x, cy - y, color);
        gfx64_put_pixel(cx - x, cy - y, color);
        gfx64_put_pixel(cx + y, cy + x, color);
        gfx64_put_pixel(cx - y, cy + x, color);
        gfx64_put_pixel(cx + y, cy - x, color);
        gfx64_put_pixel(cx - y, cy - x, color);
        y++;
        if (err < 0) {
            err += 2 * y + 1;
        } else {
            x--;
            err += 2 * (y - x) + 1;
        }
    }
}

/* ---------- 实心圆（水平线填充） ---------- */
void gfx64_fill_circle(int cx, int cy, int r, uint32_t color)
{
    if (!gfx_initialized || r < 0) return;
    for (int dy = -r; dy <= r; dy++) {
        int dx = math64_isqrt((uint32_t)(r * r - dy * dy));
        gfx64_draw_line(cx - dx, cy + dy, cx + dx, cy + dy, color);
    }
}

/* ---------- 椭圆（参数法，整数定点） ---------- */
void gfx64_draw_ellipse(int cx, int cy, int rx, int ry, uint32_t color)
{
    if (!gfx_initialized || rx < 1 || ry < 1) return;
    int n = 96;  /* 分段数 */
    int prev_x = cx + rx, prev_y = cy;
    for (int i = 1; i <= n; i++) {
        int deg = i * 360 / n;
        fixed_t c = math64_cos_deg(deg);
        fixed_t s = math64_sin_deg(deg);
        int nx = cx + FIX_TO_INT(FIX_MUL(INT_TO_FIX(rx), c));
        int ny = cy + FIX_TO_INT(FIX_MUL(INT_TO_FIX(ry), s));
        gfx64_draw_line(prev_x, prev_y, nx, ny, color);
        prev_x = nx; prev_y = ny;
    }
}

/* ---------- 圆弧（角度整数度，逆时针 0°=3点钟方向） ---------- */
void gfx64_draw_arc(int cx, int cy, int r, int a0, int a1, uint32_t color)
{
    if (!gfx_initialized || r < 0) return;
    /* 归一角度 */
    a0 = ((a0 % 360) + 360) % 360;
    a1 = ((a1 % 360) + 360) % 360;
    /* 步长随半径自适应，保证弧线平滑且不过度采样 */
    int step = 1;
    if (r > 40) step = 2;
    if (r > 100) step = 3;
    int prev_x = 0, prev_y = 0, have_prev = 0;
    int ang = a0;
    while (1) {
        fixed_t c = math64_cos_deg(ang);
        fixed_t s = math64_sin_deg(ang);
        int nx = cx + FIX_TO_INT(FIX_MUL(INT_TO_FIX(r), c));
        int ny = cy - FIX_TO_INT(FIX_MUL(INT_TO_FIX(r), s));
        if (have_prev) gfx64_draw_line(prev_x, prev_y, nx, ny, color);
        prev_x = nx; prev_y = ny; have_prev = 1;
        if (ang == a1) break;
        ang = (ang + step) % 360;
        /* 跨过终点 */
        if (a0 < a1) { if (ang > a1 || ang < a0) ang = a1; }
        else { if (ang > a1 && ang < a0) ang = a1; }
    }
}

/* ---------- 多边形填充（扫描线，偶数-奇数规则） ---------- */
void gfx64_fill_polygon(const int *xs, const int *ys, int n, uint32_t color)
{
    /* P19.2: 统一到 vg64 矢量管线 */
    if (!gfx_initialized || n < 3) return;
    vg_fill_polygon(xs, ys, n, color);
    return;
#if 0
    int ymin = ys[0], ymax = ys[0];
    for (int i = 1; i < n; i++) {
        if (ys[i] < ymin) ymin = ys[i];
        if (ys[i] > ymax) ymax = ys[i];
    }
    if (ymin < 0) ymin = 0;
    if (ymax >= gfx_height) ymax = gfx_height - 1;

    for (int y = ymin; y <= ymax; y++) {
        int xsect[32];
        int cnt = 0;
        for (int i = 0; i < n && cnt < 32; i++) {
            int j = (i + 1) % n;
            int yi = ys[i], yj = ys[j];
            if ((yi <= y && yj > y) || (yj <= y && yi > y)) {
                /* 线段与扫描线的交点 x（整数除法，避免浮点） */
                int num = (y - yi) * (xs[j] - xs[i]);
                int den = yj - yi;
                xsect[cnt++] = xs[i] + num / den;
            }
        }
        /* 排序交点 */
        for (int a = 0; a < cnt - 1; a++) {
            for (int b = a + 1; b < cnt; b++) {
                if (xsect[b] < xsect[a]) {
                    int t = xsect[a]; xsect[a] = xsect[b]; xsect[b] = t;
                }
            }
        }
        /* 成对填充 */
        for (int a = 0; a + 1 < cnt; a += 2) {
            int x0 = xsect[a], x1 = xsect[a + 1];
            gfx64_draw_line(x0, y, x1, y, color);
        }
    }
#endif
}

/* ---------- 三次贝塞尔曲线 ---------- */
void gfx64_draw_bezier3(int x0, int y0, int x1, int y1,
                        int x2, int y2, int x3, int y3, uint32_t color)
{
    if (!gfx_initialized) return;
    int steps = 48;
    int prev_x = x0, prev_y = y0;
    for (int i = 1; i <= steps; i++) {
        fixed_t t = FIX_DIV(INT_TO_FIX(i), INT_TO_FIX(steps));
        fixed_t mt = FIX_ONE - t;
        fixed_t a = FIX_MUL(FIX_MUL(mt, mt), mt);
        fixed_t b = FIX_MUL(INT_TO_FIX(3), FIX_MUL(FIX_MUL(mt, mt), t));
        fixed_t c = FIX_MUL(INT_TO_FIX(3), FIX_MUL(mt, FIX_MUL(t, t)));
        fixed_t d = FIX_MUL(FIX_MUL(t, t), t);
        int nx = FIX_TO_INT(FIX_MUL(INT_TO_FIX(x0), a) + FIX_MUL(INT_TO_FIX(x1), b) +
                            FIX_MUL(INT_TO_FIX(x2), c) + FIX_MUL(INT_TO_FIX(x3), d));
        int ny = FIX_TO_INT(FIX_MUL(INT_TO_FIX(y0), a) + FIX_MUL(INT_TO_FIX(y1), b) +
                            FIX_MUL(INT_TO_FIX(y2), c) + FIX_MUL(INT_TO_FIX(y3), d));
        gfx64_draw_line(prev_x, prev_y, nx, ny, color);
        prev_x = nx; prev_y = ny;
    }
}

/* ============================================================================
 * V0.13.2: 图形库完善 - 抗锯齿圆/弧/实心圆 + 线性渐变
 * 参考: 现代桌面(Windows/macOS)图标边缘柔和处理, 全整数定点, 无浮点
 * ==========================================================================*/

/* ---------- 抗锯齿圆环（距离采样, 边缘 alpha 混合） ---------- */
void gfx64_draw_circle_aa(int cx, int cy, int r, uint32_t color)
{
    if (!gfx_initialized || r < 0) return;
    int x0 = cx - r - 1, x1 = cx + r + 1;
    int y0 = cy - r - 1, y1 = cy + r + 1;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if ((uint32_t)x1 >= gfx_width) x1 = (int)gfx_width - 1;
    if ((uint32_t)y1 >= gfx_height) y1 = (int)gfx_height - 1;
    int r2_in  = (r - 1) * (r - 1);
    int r2_out = (r + 1) * (r + 1);
    for (int y = y0; y <= y1; y++) {
        for (int x = x0; x <= x1; x++) {
            int dx = x - cx, dy = y - cy;
            int d2 = dx * dx + dy * dy;
            if (d2 < r2_in || d2 > r2_out) continue;
            uint32_t dist = math64_isqrt((uint32_t)d2);
            int delta = (dist > (uint32_t)r) ? (int)(dist - r) : (int)(r - dist);
            int alpha = 255 - delta * 128;
            if (alpha < 0) alpha = 0;
            if (alpha > 255) alpha = 255;
            gfx64_blend_pixel(x, y, color, alpha);
        }
    }
}

/* ---------- 抗锯齿实心圆（统一 vg64 矢量管线） ---------- */
void gfx64_fill_circle_aa(int cx, int cy, int r, uint32_t color)
{
    if (!gfx_initialized || r < 0) return;
    vg_fill_circle(cx, cy, r, color);
    return;
#if 0
    int r2 = r * r;
    int r2_out = (r + 1) * (r + 1);
    for (int dy = -r - 1; dy <= r + 1; dy++) {
        for (int dx = -r - 1; dx <= r + 1; dx++) {
            int d2 = dx * dx + dy * dy;
            if (d2 < r2 || d2 > r2_out) continue;
            uint32_t dist = math64_isqrt((uint32_t)d2);
            int delta = (int)dist - r;
            int alpha = 255 - delta * 128;
            if (alpha < 0) alpha = 0;
            if (alpha > 255) alpha = 255;
            gfx64_blend_pixel(cx + dx, cy + dy, color, alpha);
        }
    }
#endif
}

/* ---------- 抗锯齿圆弧 V3: 1° 采样点 + Wu 抗锯齿线段连接
 * 每像素弧长约 1 段, AA 平滑且无角度步进锯齿; 每段一次除法, 性能远优于逐像素 atan2 ---------- */
void gfx64_draw_arc_aa(int cx, int cy, int r, int a0, int a1, uint32_t color)
{
    if (!gfx_initialized || r < 0) return;
    int a0n = ((a0 % 360) + 360) % 360;
    int a1n = ((a1 % 360) + 360) % 360;
    int prev_x = 0x7FFF0000, prev_y = 0x7FFF0000;
    int ang = a0n;
    int guard = 0;
    while (guard++ < 720) {
        fixed_t c = math64_cos_deg(ang);
        fixed_t s = math64_sin_deg(ang);
        int px = cx + FIX_TO_INT(FIX_MUL(INT_TO_FIX(r), c));
        int py = cy - FIX_TO_INT(FIX_MUL(INT_TO_FIX(r), s));
        if (prev_x != 0x7FFF0000 && (px != prev_x || py != prev_y)) {
            gfx64_draw_line_aa(prev_x, prev_y, px, py, color);
        }
        prev_x = px; prev_y = py;
        if (ang == a1n) break;
        ang = (ang + 1) % 360;
        if (a0n <= a1n) { if (ang > a1n || ang < a0n) ang = a1n; }
        else            { if (ang > a1n && ang < a0n) ang = a1n; }
    }
}

/* ---------- 线性渐变填充（vertical=1 垂直, 0 水平, 2 对角左上→右下; c1→c2） ---------- */
void gfx64_fill_rect_gradient(int x, int y, int w, int h,
                              uint32_t c1, uint32_t c2, int vertical)
{
    if (!gfx_initialized || w <= 0 || h <= 0) return;
    int r1 = (c1 >> 16) & 0xFF, g1 = (c1 >> 8) & 0xFF, b1 = c1 & 0xFF;
    int r2 = (c2 >> 16) & 0xFF, g2 = (c2 >> 8) & 0xFF, b2 = c2 & 0xFF;
    int den = vertical ? (h - 1) : (w - 1);
    if (den <= 0) den = 1;
    for (int j = y; j < y + h && (uint32_t)j < gfx_height; j++) {
        for (int i = x; i < x + w && (uint32_t)i < gfx_width; i++) {
            int t;
            if (vertical == 2) {        /* 对角：左上→右下 */
                t = (j - y) + (i - x);
                den = (h - 1) + (w - 1);
                if (den <= 0) den = 1;
            } else {
                t = vertical ? (j - y) : (i - x);
            }
            int a = (t * 255) / den;
            int ia = 255 - a;
            uint8_t r = (uint8_t)((r1 * ia + r2 * a) >> 8);
            uint8_t g = (uint8_t)((g1 * ia + g2 * a) >> 8);
            uint8_t b = (uint8_t)((b1 * ia + b2 * a) >> 8);
            gfx64_put_pixel(i, j, (r << 16) | (g << 8) | b);
        }
    }
}

/* ---------- 径向渐变圆（中心 c1 → 边缘 c2, 距离插值） ---------- */
void gfx64_fill_circle_gradient(int cx, int cy, int r, uint32_t c1, uint32_t c2)
{
    if (!gfx_initialized || r <= 0) return;
    int r1 = (c1 >> 16) & 0xFF, g1 = (c1 >> 8) & 0xFF, b1 = c1 & 0xFF;
    int r2 = (c2 >> 16) & 0xFF, g2 = (c2 >> 8) & 0xFF, b2 = c2 & 0xFF;
    int r2i = r * r;
    for (int dy = -r; dy <= r; dy++) {
        for (int dx = -r; dx <= r; dx++) {
            int d2 = dx * dx + dy * dy;
            if (d2 > r2i) continue;
            uint32_t dist = math64_isqrt((uint32_t)d2);
            int t = (int)(dist * 255 / (uint32_t)r);
            int ia = 255 - t;
            uint8_t rr = (uint8_t)((r1 * ia + r2 * t) >> 8);
            uint8_t gg = (uint8_t)((g1 * ia + g2 * t) >> 8);
            uint8_t bb = (uint8_t)((b1 * ia + b2 * t) >> 8);
            gfx64_put_pixel(cx + dx, cy + dy, (rr << 16) | (gg << 8) | bb);
        }
    }
    /* 边缘 AA 混合 */
    gfx64_fill_circle_aa(cx, cy, r, c2);
}

/* ============================================================================
 * V0.13.3: 鼠标光标 AA 渲染（标准箭头, 黑色描边 + 白色主体 + 边缘柔和）
 * 参考 Windows/macOS 指针：硬边靠1px描边+背景混合消除锯齿观感
 * ==========================================================================*/

/* 标准箭头模板：1=主体, 2=描边, 0=透明（12x18） */
void gfx64_draw_mouse_cursor(int x, int y, uint32_t color)
{
    if (!gfx_initialized) return;
    /* V0.54.12: 经典 "^" 形箭头指针 — 对称尖顶 + 短竖杆, 描边黑/填充浅色
     * 模板 12x18: 0=空 1=填充 2=描边。尖顶在 (5,0), 热点左移 5px 对齐尖端 */
    x -= 5;
    static const uint8_t ARROW[18][12] = {
        {0,0,0,0,0,2,0,0,0,0,0,0},
        {0,0,0,0,2,1,2,0,0,0,0,0},
        {0,0,0,2,1,1,1,2,0,0,0,0},
        {0,0,2,1,1,1,1,1,2,0,0,0},
        {0,2,1,1,1,1,1,1,1,2,0,0},
        {2,1,1,1,1,1,1,1,1,1,2,0},
        {2,1,1,1,1,1,1,1,1,1,1,2},
        {2,1,1,1,1,1,1,1,1,1,1,2},
        {2,2,1,1,1,1,1,1,1,1,2,2},
        {0,2,1,1,1,1,1,1,1,2,0,0},
        {0,0,2,1,1,1,1,1,2,0,0,0},
        {0,0,0,2,1,1,1,2,0,0,0,0},
        {0,0,0,2,1,1,1,2,0,0,0,0},
        {0,0,0,2,1,1,1,2,0,0,0,0},
        {0,0,0,2,1,1,1,2,0,0,0,0},
        {0,0,0,2,1,1,1,2,0,0,0,0},
        {0,0,0,2,1,1,1,2,0,0,0,0},
        {0,0,0,2,2,2,2,2,0,0,0,0},
    };
    for (int j = 0; j < 18; j++) {
        for (int i = 0; i < 12; i++) {
            uint8_t v = ARROW[j][i];
            if (v == 0) continue;
            if (v == 2) {
                /* 描边：黑色 */
                gfx64_put_pixel(x + i, y + j, 0x000000);
            } else {
                gfx64_put_pixel(x + i, y + j, color);
            }
        }
    }
    /* 边缘 AA：对模板外1px的4邻域像素做 96 alpha 混合, 柔化描边 */
    int dxs[4] = {1, -1, 0, 0};
    int dys[4] = {0, 0, 1, -1};
    for (int j = 0; j < 18; j++) {
        for (int i = 0; i < 12; i++) {
            if (ARROW[j][i] == 0) {
                for (int k = 0; k < 4; k++) {
                    int nx = i + dxs[k], ny = j + dys[k];
                    if (nx >= 0 && nx < 12 && ny >= 0 && ny < 18 && ARROW[ny][nx] != 0) {
                        gfx64_blend_pixel(x + i, y + j, 0x000000, 96);
                        break;
                    }
                }
            }
        }
    }
}

/* ============================================================================
 * V0.13.3: 图标库标准化 API（参考 Windows/GTK 图标库思路）
 * 通用矢量图标：WIFI / BATTERY / VOLUME / SETTINGS / POWER
 * 任何 UI（顶栏/控制中心/设置/启动器）复用同一绘制路径, 尺寸自适应
 * ==========================================================================*/
#define GFX64_ICON_WIFI      0
#define GFX64_ICON_BATTERY   1
#define GFX64_ICON_VOLUME    2
#define GFX64_ICON_SETTINGS  3
#define GFX64_ICON_POWER     4
#define GFX64_ICON_FOLDER    5   /* V0.13.7 P4: 文件夹 */
#define GFX64_ICON_FILE      6   /* V0.13.7 P4: 文件 */
/* V0.13.9 P11.1: 文件类型图标 */
#define GFX64_ICON_TEXT      7   /* 文本文档 */
#define GFX64_ICON_IMAGE     8   /* 图片 */
#define GFX64_ICON_AUDIO     9   /* 音频 */
#define GFX64_ICON_VIDEO     10  /* 视频 */
#define GFX64_ICON_ARCHIVE   11  /* 压缩包 */
#define GFX64_ICON_PDF       12  /* PDF 文档 */
#define GFX64_ICON_EXE       13  /* 可执行/程序 */
#define GFX64_ICON_CODE      14  /* 代码 */
#define GFX64_ICON_SHEET     15  /* 表格 */
#define GFX64_ICON_FONT      16  /* 字体 */
/* V0.13.9 P11.1: 系统状态/工具图标 */
#define GFX64_ICON_SEARCH    17  /* 放大镜 */
#define GFX64_ICON_REFRESH   18  /* 刷新 */
#define GFX64_ICON_HOME      19  /* 主目录 */
#define GFX64_ICON_UPLOAD    20  /* 上传 */
#define GFX64_ICON_DOWNLOAD  21  /* 下载 */
#define GFX64_ICON_SHARE     22  /* 共享 */
#define GFX64_ICON_TRASH     23  /* 回收站 */
#define GFX64_ICON_INFO      24  /* 信息 */
#define GFX64_ICON_WARNING   25  /* 警告 */
#define GFX64_ICON_ERROR     26  /* 错误 */
#define GFX64_ICON_CLOCK     27  /* 时钟 */
#define GFX64_ICON_CALENDAR  28  /* 日历 */
#define GFX64_ICON_LOCATION  29  /* GPS 定位 */
#define GFX64_ICON_WEATHER   30  /* 天气 */
#define GFX64_ICON_GLOBE     31  /* 多语言/地球 */
#define GFX64_ICON_NETWORK   32  /* 网络节点 */

/* P11.3: 图标辅助 — 2px 粗线 (小尺寸图标可辨的关键) */
static void icon_line2(int x1, int y1, int x2, int y2, uint32_t c)
{
    gfx64_draw_line_aa(x1, y1, x2, y2, c);
    gfx64_draw_line_aa(x1 + 1, y1, x2 + 1, y2, c);
}
static void icon_h2(int x1, int x2, int y, uint32_t c)
{
    gfx64_fill_rect(x1, y, x2 - x1 + 1, 2, c);
}
static void icon_v2(int x, int y1, int y2, uint32_t c)
{
    gfx64_fill_rect(x, y1, 2, y2 - y1 + 1, c);
}

void gfx64_icon_draw(int id, int x, int y, int size, uint32_t fg, uint32_t hole_bg, int param)
{
    if (!gfx_initialized || size < 8) return;
    switch (id) {
    case GFX64_ICON_WIFI: {
        /* V0.13.8 S4: WiFi 标准图标 — 底部圆点 + 3 条 2px 加粗同心弧,
         * 弧间距均匀(参考 Material/Windows 状态栏), 20px 下清晰可辨 */
        int cx = x + size / 2;
        int by = y + size - 2;
        gfx64_fill_circle_aa(cx, by - 1, 2, fg);
        for (int ring = 1; ring <= 3; ring++) {
            int r = ring * (size / 4) - 1;
            if (r < 4) r = 4;
            /* 2px 线宽: 双半径 AA 弧并排 (真距离 AA, 边缘平滑不糊) */
            gfx64_draw_arc_aa(cx, by, r, 20, 160, fg);
            gfx64_draw_arc_aa(cx, by, r + 1, 20, 160, fg);
        }
        break;
    }
    case GFX64_ICON_BATTERY: {
        int w = size - 3;
        int h = size / 2 + 2;
        int by = y + (size - h) / 2;
        gfx64_draw_rounded_rect(x, by, w, h, 2, fg);
        gfx64_fill_rect(x + w, by + h / 4, 2, h / 2, fg);
        int percent = (param >= 0 && param <= 100) ? param : 75;
        int fill_w = (w - 3) * percent / 100;
        if (fill_w > 0) {
            uint32_t fill_color = (percent > 50) ? 0x52C41A :
                                  (percent > 25) ? 0xFAAD14 : 0xEA6668;
            gfx64_fill_rounded_rect(x + 1, by + 1, fill_w, h - 2, 1, fill_color);
        }
        break;
    }
    case GFX64_ICON_VOLUME: {
        int cy = y + size / 2;
        int bx = x + 1;
        int bw = size / 3;
        int px[4] = { bx, bx, bx + bw, bx + bw };
        int py[4] = { cy - 1, cy + 1, cy - 4, cy + 4 };
        gfx64_fill_polygon(px, py, 4, fg);
        int qx[4] = { bx + bw, bx + bw, bx + bw + size / 4, bx + bw + size / 4 };
        int qy[4] = { cy - 3, cy + 3, cy - 5, cy + 5 };
        gfx64_fill_polygon(qx, qy, 4, fg);
        int arc_cx = bx + bw + size / 4;
        for (int i = 1; i <= 2; i++) {
            int r = size / 4 + i * (size / 6);
            gfx64_draw_arc_aa(arc_cx, cy, r, 310, 50, fg);
        }
        break;
    }
    case GFX64_ICON_SETTINGS: {
        int cx = x + size / 2;
        int cy = y + size / 2;
        int r = size / 2 - 2;
        gfx64_draw_circle_aa(cx, cy, r, fg);
        for (int i = 0; i < 8; i++) {
            int deg = i * 45;
            fixed_t c = math64_cos_deg(deg);
            fixed_t s = math64_sin_deg(deg);
            int x1 = cx + FIX_TO_INT(FIX_MUL(INT_TO_FIX(r - 1), c));
            int y1 = cy - FIX_TO_INT(FIX_MUL(INT_TO_FIX(r - 1), s));
            int x2 = cx + FIX_TO_INT(FIX_MUL(INT_TO_FIX(r + 1), c));
            int y2 = cy - FIX_TO_INT(FIX_MUL(INT_TO_FIX(r + 1), s));
            gfx64_draw_line_aa(x1, y1, x2, y2, fg);
        }
        gfx64_fill_circle_aa(cx, cy, r / 3, hole_bg);
        gfx64_draw_circle_aa(cx, cy, r / 3, fg);
        break;
    }
    case GFX64_ICON_POWER: {
        int cx = x + size / 2;
        int cy = y + size / 2 + 1;
        int r = size / 2 - 2;
        gfx64_draw_arc_aa(cx, cy, r, 105, 75, fg);
        gfx64_draw_line_aa(cx, cy - r - 1, cx, cy - r - 2 - r / 4, fg);
        break;
    }
    case GFX64_ICON_FOLDER: {
        /* 文件夹: 底部矩形 + 顶部小折角 */
        int w = size - 2, h = size - 3;
        gfx64_draw_rounded_rect(x, y + h / 3, w, h - h / 3, 2, fg);
        gfx64_draw_line_aa(x, y + h / 3, x + size / 3, y, fg);
        gfx64_draw_line_aa(x + size / 3, y, x + size / 2, y + h / 3, fg);
        break;
    }
    case GFX64_ICON_FILE: {
        /* 文件: 矩形 + 折角 */
        int w = size - 4, h = size - 3;
        gfx64_draw_rect(x + 1, y, w, h, fg);
        gfx64_draw_line_aa(x + w - h / 2, y, x + w - 1, y + h / 2 - 1, fg);
        gfx64_draw_line_aa(x + w - 1, y + h / 2 - 1, x + w - h / 2, y + h / 2 - 1, fg);
        break;
    }
    case GFX64_ICON_TEXT: {
        /* 文本文档: 蓝底徽章 + 白页 + 蓝横线 */
        int s = size;
        gfx64_fill_rounded_rect(x, y, s, s, s / 4, 0x4A90D9);
        gfx64_fill_rect(x + s / 4, y + s / 5, s / 2, s * 3 / 5, 0xFFFFFF);
        icon_h2(x + s / 4 + 1, x + s / 4 + s / 2 - 2, y + s / 3, 0x4A90D9);
        icon_h2(x + s / 4 + 1, x + s / 4 + s / 2 - 2, y + s / 2, 0x4A90D9);
        break;
    }
    case GFX64_ICON_IMAGE: {
        /* 图片: 绿底徽章 + 白太阳 + 白山 */
        int s = size;
        gfx64_fill_rounded_rect(x, y, s, s, s / 4, 0x5CB85C);
        gfx64_fill_circle_aa(x + s - s / 3, y + s / 3, s / 6, 0xFFFFFF);
        icon_line2(x + s / 5, y + s * 3 / 5, x + s / 3, y + s * 2 / 5, 0xFFFFFF);
        icon_line2(x + s / 3, y + s * 2 / 5, x + s / 2, y + s * 3 / 5, 0xFFFFFF);
        icon_line2(x + s / 2, y + s * 3 / 5, x + s - s / 5, y + s * 3 / 5, 0xFFFFFF);
        break;
    }
    case GFX64_ICON_AUDIO: {
        /* 音频: 橙底徽章 + 白音符 */
        int s = size;
        gfx64_fill_rounded_rect(x, y, s, s, s / 4, 0xE8A33D);
        gfx64_fill_circle_aa(x + s / 3, y + s * 3 / 5, s / 5, 0xFFFFFF);
        icon_v2(x + s / 3, y + s * 3 / 5, y + s / 4, 0xFFFFFF);
        icon_line2(x + s / 3, y + s / 4, x + s * 2 / 3, y + s / 5, 0xFFFFFF);
        icon_v2(x + s * 2 / 3, y + s / 5, y + s * 2 / 5, 0xFFFFFF);
        break;
    }
    case GFX64_ICON_VIDEO: {
        /* 视频: 红底徽章 + 白播放三角 */
        int s = size;
        gfx64_fill_rounded_rect(x, y, s, s, s / 4, 0xD9534F);
        int tx[3] = { x + s / 3, x + s / 3, x + s * 2 / 3 };
        int ty[3] = { y + s / 4, y + s * 3 / 4, y + s / 2 };
        gfx64_fill_polygon(tx, ty, 3, 0xFFFFFF);
        break;
    }
    case GFX64_ICON_ARCHIVE: {
        /* 压缩包: 棕底徽章 + 白盒 + 拉链 */
        int s = size;
        gfx64_fill_rounded_rect(x, y, s, s, s / 4, 0xA67C52);
        gfx64_draw_rounded_rect(x + s / 4, y + s / 4, s / 2, s / 2, 2, 0xFFFFFF);
        icon_h2(x + s / 4, x + s * 3 / 4, y + s / 4, 0xFFFFFF);
        icon_v2(x + s / 3, y + s / 4, y + s / 2, 0xFFFFFF);
        icon_v2(x + s * 2 / 3, y + s / 4, y + s / 2, 0xFFFFFF);
        icon_h2(x + s / 4, x + s * 3 / 4, y + s / 2, 0xFFFFFF);
        break;
    }
    case GFX64_ICON_PDF: {
        /* PDF: 红底徽章 + 白页 + 红 P */
        int s = size;
        gfx64_fill_rounded_rect(x, y, s, s, s / 4, 0xE05252);
        gfx64_fill_rect(x + s / 4, y + s / 5, s / 2, s * 3 / 5, 0xFFFFFF);
        icon_h2(x + s / 4 + 1, x + s / 4 + s / 2 - 2, y + s / 3, 0xE05252);
        icon_h2(x + s / 4 + 1, x + s / 4 + s / 2 - 2, y + s / 2, 0xE05252);
        break;
    }
    case GFX64_ICON_EXE: {
        /* 可执行: 灰底徽章 + 白齿轮 */
        int s = size;
        gfx64_fill_rounded_rect(x, y, s, s, s / 4, 0x7F8C8D);
        int cx = x + s / 2, cy = y + s / 2;
        gfx64_fill_circle_aa(cx, cy, s / 2 - 2, 0xFFFFFF);
        gfx64_fill_circle_aa(cx, cy, s / 2 - 4, 0x7F8C8D);
        for (int i = 0; i < 8; i++) {
            int deg = i * 45;
            fixed_t cc = math64_cos_deg(deg), sn = math64_sin_deg(deg);
            int x1 = cx + FIX_TO_INT(FIX_MUL(INT_TO_FIX(s / 2 - 2), cc));
            int y1 = cy - FIX_TO_INT(FIX_MUL(INT_TO_FIX(s / 2 - 2), sn));
            int x2 = cx + FIX_TO_INT(FIX_MUL(INT_TO_FIX(s / 2 - 1), cc));
            int y2 = cy - FIX_TO_INT(FIX_MUL(INT_TO_FIX(s / 2 - 1), sn));
            icon_line2(x1, y1, x2, y2, 0xFFFFFF);
        }
        gfx64_fill_circle_aa(cx, cy, s / 6, 0xFFFFFF);
        break;
    }
    case GFX64_ICON_CODE: {
        /* 代码: 青底徽章 + 白尖括号 */
        int s = size;
        gfx64_fill_rounded_rect(x, y, s, s, s / 4, 0x3F9E9E);
        int cy = y + s / 2;
        icon_line2(x + s / 5, cy - s / 4, x + s / 2, cy + s / 4, 0xFFFFFF);
        icon_line2(x + s / 5, cy + s / 4, x + s / 2, cy - s / 4, 0xFFFFFF);
        icon_line2(x + s * 4 / 5, cy - s / 4, x + s / 2, cy + s / 4, 0xFFFFFF);
        icon_line2(x + s * 4 / 5, cy + s / 4, x + s / 2, cy - s / 4, 0xFFFFFF);
        break;
    }
    case GFX64_ICON_SHEET: {
        /* 表格: 绿底徽章 + 白网格 */
        int s = size;
        gfx64_fill_rounded_rect(x, y, s, s, s / 4, 0x52A25C);
        gfx64_draw_rounded_rect(x + s / 4, y + s / 4, s / 2, s / 2, 1, 0xFFFFFF);
        icon_v2(x + s / 3, y + s / 4, y + s * 3 / 4, 0xFFFFFF);
        icon_v2(x + s * 2 / 3, y + s / 4, y + s * 3 / 4, 0xFFFFFF);
        icon_h2(x + s / 4, x + s * 3 / 4, y + s / 2, 0xFFFFFF);
        break;
    }
    case GFX64_ICON_FONT: {
        /* 字体: 紫底徽章 + 白 A */
        int s = size;
        gfx64_fill_rounded_rect(x, y, s, s, s / 4, 0x9B6BBF);
        int cy = y + s * 3 / 4;
        icon_line2(x + s / 4, cy, x + s / 2, y + s / 4, 0xFFFFFF);
        icon_line2(x + s * 3 / 4, cy, x + s / 2, y + s / 4, 0xFFFFFF);
        icon_h2(x + s / 2 - s / 6, x + s / 2 + s / 6, y + s / 2, 0xFFFFFF);
        break;
    }
    case GFX64_ICON_SEARCH: {
        /* 放大镜: 粗圆 + 粗手柄 */
        int s = size;
        gfx64_fill_circle_aa(x + s / 2 - 1, y + s / 2 - 1, s / 3, fg);
        gfx64_fill_circle_aa(x + s / 2 - 1, y + s / 2 - 1, s / 3 - 2, hole_bg);
        icon_line2(x + s / 2 + s / 6, y + s / 2 + s / 6, x + s - 2, y + s - 2, fg);
        break;
    }
    case GFX64_ICON_REFRESH: {
        /* 刷新: 粗弧 + 粗箭头 */
        int s = size;
        int cx = x + s / 2, cy = y + s / 2, r = s / 3;
        gfx64_draw_arc_aa(cx, cy, r, 40, 280, fg);
        gfx64_draw_arc_aa(cx, cy, r + 1, 40, 280, fg);
        int ex = cx + FIX_TO_INT(FIX_MUL(INT_TO_FIX(r), math64_cos_deg(40)));
        int ey = cy - FIX_TO_INT(FIX_MUL(INT_TO_FIX(r), math64_sin_deg(40)));
        gfx64_fill_polygon((int[3]){ ex, ex - 4, ex - 1 }, (int[3]){ ey, ey + 3, ey + 5 }, 3, fg);
        break;
    }
    case GFX64_ICON_HOME: {
        /* 主页: 粗屋顶 + 填充房身 */
        int s = size;
        gfx64_fill_rect(x + s / 5, y + s / 2, s * 3 / 5, s * 2 / 5, fg);
        icon_line2(x + s / 5, y + s / 2, x + s / 2, y + s / 6, fg);
        icon_line2(x + s * 4 / 5, y + s / 2, x + s / 2, y + s / 6, fg);
        break;
    }
    case GFX64_ICON_UPLOAD: {
        int s = size;
        int cy = y + s / 2;
        icon_v2(x + s / 2, y + s / 6, cy + s / 4, fg);
        gfx64_fill_polygon((int[3]){ x + s / 2 - s / 6, y + s / 6, x + s / 2 + s / 6 }, (int[3]){ y + s / 6, y + s / 6, y + s / 6 }, 3, fg);
        icon_line2(x + s / 2 - s / 6, cy, x + s / 2, y + s / 6, fg);
        icon_line2(x + s / 2 + s / 6, cy, x + s / 2, y + s / 6, fg);
        icon_h2(x + s / 6, x + s * 5 / 6, y + s - 2, fg);
        break;
    }
    case GFX64_ICON_DOWNLOAD: {
        int s = size;
        int cy = y + s / 2;
        icon_v2(x + s / 2, y + s / 6, cy + s / 4, fg);
        icon_line2(x + s / 2 - s / 6, cy - s / 4, x + s / 2, cy + s / 4, fg);
        icon_line2(x + s / 2 + s / 6, cy - s / 4, x + s / 2, cy + s / 4, fg);
        icon_h2(x + s / 6, x + s * 5 / 6, y + s - 2, fg);
        break;
    }
    case GFX64_ICON_SHARE: {
        int s = size;
        gfx64_fill_circle_aa(x + s / 6, y + s / 6, s / 8, fg);
        gfx64_fill_circle_aa(x + s * 5 / 6, y + s / 6, s / 8, fg);
        gfx64_fill_circle_aa(x + s / 2, y + s * 5 / 6, s / 8, fg);
        icon_line2(x + s / 6, y + s / 6, x + s * 5 / 6, y + s / 6, fg);
        icon_line2(x + s / 6, y + s / 6, x + s / 2, y + s * 5 / 6, fg);
        icon_line2(x + s * 5 / 6, y + s / 6, x + s / 2, y + s * 5 / 6, fg);
        break;
    }
    case GFX64_ICON_TRASH: {
        int s = size;
        int w = s - s / 3, h = s - s / 3;
        gfx64_fill_rounded_rect(x + s / 3, y + s / 6, s / 3, s / 10, 2, fg);
        gfx64_fill_rounded_rect(x + s / 6, y + s / 4, w, h, 2, fg);
        gfx64_fill_rect(x + s / 3, y + s / 4, s / 3, h, hole_bg);
        icon_v2(x + s / 3, y + s / 4, y + s - s / 6, fg);
        icon_v2(x + s / 2, y + s / 4, y + s - s / 6, fg);
        break;
    }
    case GFX64_ICON_INFO: {
        int s = size;
        gfx64_fill_circle_aa(x + s / 2, y + s / 2, s / 2 - 2, fg);
        gfx64_fill_circle_aa(x + s / 2, y + s / 2, s / 2 - 4, hole_bg);
        gfx64_fill_circle_aa(x + s / 2, y + s / 2 - s / 6, s / 10, hole_bg);
        icon_v2(x + s / 2, y + s / 2 - s / 12, y + s * 3 / 5, hole_bg);
        break;
    }
    case GFX64_ICON_WARNING: {
        int s = size;
        int cx = x + s / 2;
        int px[3] = { cx, x + s / 6, x + s * 5 / 6 };
        int py[3] = { y + s / 6, y + s * 5 / 6, y + s * 5 / 6 };
        gfx64_fill_polygon(px, py, 3, fg);
        gfx64_fill_rect(cx - s / 16, y + s / 3, s / 8, s / 6, hole_bg);
        gfx64_fill_circle_aa(cx, y + s * 2 / 3, s / 12, hole_bg);
        break;
    }
    case GFX64_ICON_ERROR: {
        int s = size;
        gfx64_fill_circle_aa(x + s / 2, y + s / 2, s / 2 - 2, fg);
        gfx64_fill_circle_aa(x + s / 2, y + s / 2, s / 2 - 4, hole_bg);
        icon_line2(x + s / 2 - s / 6, y + s / 2 - s / 6, x + s / 2 + s / 6, y + s / 2 + s / 6, hole_bg);
        icon_line2(x + s / 2 - s / 6, y + s / 2 + s / 6, x + s / 2 + s / 6, y + s / 2 - s / 6, hole_bg);
        break;
    }
    case GFX64_ICON_CLOCK: {
        int s = size;
        int cx = x + s / 2, cy = y + s / 2;
        gfx64_fill_circle_aa(cx, cy, s / 2 - 2, fg);
        gfx64_fill_circle_aa(cx, cy, s / 2 - 4, hole_bg);
        icon_v2(cx, cy - s / 6, cy - s / 4, hole_bg);
        icon_line2(cx, cy, cx + s / 5, cy + s / 6, hole_bg);
        break;
    }
    case GFX64_ICON_CALENDAR: {
        int s = size;
        gfx64_fill_rounded_rect(x + s / 6, y + s / 4, s * 2 / 3, s * 2 / 3, 2, fg);
        gfx64_fill_rect(x + s / 3, y + s / 4, s / 3, s / 6, hole_bg);
        gfx64_fill_rect(x + s / 3, y + s / 8, s / 12, s / 6, hole_bg);
        gfx64_fill_rect(x + s * 7 / 12, y + s / 8, s / 12, s / 6, hole_bg);
        break;
    }
    case GFX64_ICON_LOCATION: {
        int s = size;
        int cx = x + s / 2;
        int cy = y + s / 3;
        gfx64_fill_circle_aa(cx, cy, s / 4, fg);
        gfx64_fill_circle_aa(cx, cy, s / 4 - 2, hole_bg);
        gfx64_fill_polygon((int[3]){ cx - s / 4, cx + s / 4, cx }, (int[3]){ cy + s / 4, cy + s / 4, y + s - 2 }, 3, fg);
        break;
    }
    case GFX64_ICON_WEATHER: {
        /* 天气: 填充云 + 白太阳 */
        int s = size;
        int cx = x + s * 2 / 3, cy = y + s * 3 / 5;
        gfx64_fill_circle_aa(cx - s / 5, cy, s / 5, fg);
        gfx64_fill_circle_aa(cx + s / 6, cy - s / 10, s / 4, fg);
        gfx64_fill_rect(cx - s / 3, cy - s / 16, s * 2 / 3, s / 4, fg);
        int sx = x + s / 3, sy = y + s / 3;
        gfx64_fill_circle_aa(sx, sy, s / 7, fg);
        for (int i = 0; i < 6; i++) {
            int deg = i * 60;
            fixed_t cc = math64_cos_deg(deg), sn = math64_sin_deg(deg);
            int r1 = s / 7 + 1, r2 = s / 7 + 3;
            int x1 = sx + FIX_TO_INT(FIX_MUL(INT_TO_FIX(r1), cc));
            int y1 = sy - FIX_TO_INT(FIX_MUL(INT_TO_FIX(r1), sn));
            int x2 = sx + FIX_TO_INT(FIX_MUL(INT_TO_FIX(r2), cc));
            int y2 = sy - FIX_TO_INT(FIX_MUL(INT_TO_FIX(r2), sn));
            icon_line2(x1, y1, x2, y2, fg);
        }
        break;
    }
    case GFX64_ICON_GLOBE: {
        int s = size;
        int cx = x + s / 2, cy = y + s / 2, r = s / 2 - 2;
        gfx64_draw_circle_aa(cx, cy, r, fg);
        gfx64_draw_circle_aa(cx, cy, r + 1, fg);
        icon_h2(x + s / 4, x + s * 3 / 4, cy, fg);
        gfx64_draw_arc_aa(cx, cy, r / 2, 90, 270, fg);
        gfx64_draw_arc_aa(cx, cy, r / 2, 270, 90, fg);
        break;
    }
    case GFX64_ICON_NETWORK: {
        int s = size;
        int cy = y + s / 2;
        gfx64_fill_circle_aa(x + s / 6, cy, s / 8, fg);
        gfx64_fill_circle_aa(x + s * 5 / 6, cy, s / 8, fg);
        gfx64_fill_circle_aa(x + s / 2, y + s / 6, s / 8, fg);
        icon_line2(x + s / 6, cy, x + s / 2, y + s / 6, fg);
        icon_line2(x + s / 2, y + s / 6, x + s * 5 / 6, cy, fg);
        icon_h2(x + s / 6, x + s * 5 / 6, cy, fg);
        break;
    }
    default:
        break;
    }
}

/* P13: 位图图标渲染 — RGBA 源缩放至 (x,y,w,h), alpha 混合到当前 target
 * (Windows 11 风格图标由外部工具生成, 48x48 RGBA 数组嵌入) */
/* P16: 单色位掩码图标 blit (Win11 任务栏风格托盘图标, 最近邻缩放, 只写符号像素) */
void gfx64_blit_mask(int x, int y, int w, int h,
                     const uint32_t *rows, uint32_t color)
{
    if (!gfx_initialized || !rows || w <= 0 || h <= 0) return;
    uint8_t *fb = gfx64_get_framebuffer();
    int W = gfx_width, H = gfx_height;
    for (int dy = 0; dy < h; dy++) {
        int sy = dy * 32 / h;
        if (sy > 31) sy = 31;
        int yy = y + dy;
        if (yy < 0 || yy >= H) continue;
        uint32_t bits = rows[sy];
        for (int dx = 0; dx < w; dx++) {
            int sx = dx * 32 / w;
            if (sx > 31) sx = 31;
            if (!(bits & (1u << (31 - sx)))) continue;
            int xx = x + dx;
            if (xx < 0 || xx >= W) continue;
            uint32_t *dst = (uint32_t *)fb + yy * W + xx;
            *dst = color;
        }
    }
}

/* P18.1: 64x64 掩码 blit (每行 2×uint32: hi=左半, lo=右半; bit63=最左) */
void gfx64_blit_mask64(int x, int y, int w, int h,
                       const uint32_t *rows, uint32_t color)
{
    if (!gfx_initialized || !rows || w <= 0 || h <= 0) return;
    uint8_t *fb = gfx64_get_framebuffer();
    int W = gfx_width, H = gfx_height;
    for (int dy = 0; dy < h; dy++) {
        int sy = dy * 64 / h;
        if (sy > 63) sy = 63;
        int yy = y + dy;
        if (yy < 0 || yy >= H) continue;
        const uint32_t *r = &rows[sy * 2];
        for (int dx = 0; dx < w; dx++) {
            int sx = dx * 64 / w;
            if (sx > 63) sx = 63;
            uint32_t bits = (sx < 32) ? r[0] : r[1];
            if (!(bits & (1u << (31 - (sx & 31))))) continue;
            int xx = x + dx;
            if (xx < 0 || xx >= W) continue;
            uint32_t *dst = (uint32_t *)fb + yy * W + xx;
            *dst = color;
        }
    }
}

/* P19.5: 64x64 掩码 → 任意 w×h 抗锯齿混合 (4×4 子采样面积覆盖率 → alpha 混合) */
void gfx64_blit_mask64_aa(int x, int y, int w, int h,
                          const uint32_t *rows, uint32_t color)
{
    if (!gfx_initialized || !rows || w <= 0 || h <= 0) return;
    uint8_t *fb = gfx64_get_framebuffer();
    int W = gfx_width, H = gfx_height;
    uint8_t sr = (color >> 16) & 0xFF, sg = (color >> 8) & 0xFF, sb = color & 0xFF;
    for (int dy = 0; dy < h; dy++) {
        int yy = y + dy;
        if (yy < 0 || yy >= H) continue;
        for (int dx = 0; dx < w; dx++) {
            int xx = x + dx;
            if (xx < 0 || xx >= W) continue;
            int cov = 0;
            for (int j = 0; j < 4; j++) {
                int sy = (dy * 64 + j * 16) / h;
                if (sy > 63) sy = 63;
                const uint32_t *r = &rows[sy * 2];
                for (int i = 0; i < 4; i++) {
                    int sx = (dx * 64 + i * 16) / w;
                    if (sx > 63) sx = 63;
                    uint32_t bits = (sx < 32) ? r[0] : r[1];
                    if (bits & (1u << (31 - (sx & 31)))) cov++;
                }
            }
            if (cov == 0) continue;
            uint32_t *dst = (uint32_t *)fb + yy * W + xx;
            if (cov == 16) { *dst = color; continue; }
            uint32_t bg = *dst;
            uint32_t a = cov * 16;
            uint8_t dr = (uint8_t)((sr * a + ((bg >> 16) & 0xFF) * (255 - a)) >> 8);
            uint8_t dg = (uint8_t)((sg * a + ((bg >> 8) & 0xFF) * (255 - a)) >> 8);
            uint8_t db = (uint8_t)((sb * a + (bg & 0xFF) * (255 - a)) >> 8);
            *dst = (dr << 16) | (dg << 8) | db;
        }
    }
}

/* P18.2: 128x128 掩码 blit (每行 128bit = 4×uint32; word0=最左32bit, bit127=最左) */
void gfx64_blit_mask128(int x, int y, int w, int h,
                        const uint32_t *rows, uint32_t color)
{
    if (!gfx_initialized || !rows || w <= 0 || h <= 0) return;
    uint8_t *fb = gfx64_get_framebuffer();
    int W = gfx_width, H = gfx_height;
    for (int dy = 0; dy < h; dy++) {
        int sy = dy * 128 / h;
        if (sy > 127) sy = 127;
        int yy = y + dy;
        if (yy < 0 || yy >= H) continue;
        const uint32_t *r = &rows[sy * 4];
        for (int dx = 0; dx < w; dx++) {
            int sx = dx * 128 / w;
            if (sx > 127) sx = 127;
            uint32_t bits = r[sx >> 5];
            if (!(bits & (1u << (31 - (sx & 31))))) continue;
            int xx = x + dx;
            if (xx < 0 || xx >= W) continue;
            uint32_t *dst = (uint32_t *)fb + yy * W + xx;
            *dst = color;
        }
    }
}

/* P19.5: 128x128 掩码 → 任意 w×h 抗锯齿混合 (4×4 子采样覆盖率 → alpha 混合)
 * 位格式同 blit_mask128: 每行 4×uint32; sx>>5=word, bit31-(sx&31) 由左到右 */
void gfx64_blit_mask128_aa(int x, int y, int w, int h,
                           const uint32_t *rows, uint32_t color)
{
    if (!gfx_initialized || !rows || w <= 0 || h <= 0) return;
    uint8_t *fb = gfx64_get_framebuffer();
    int W = gfx_width, H = gfx_height;
    uint8_t sr = (color >> 16) & 0xFF, sg = (color >> 8) & 0xFF, sb = color & 0xFF;
    for (int dy = 0; dy < h; dy++) {
        int yy = y + dy;
        if (yy < 0 || yy >= H) continue;
        for (int dx = 0; dx < w; dx++) {
            int xx = x + dx;
            if (xx < 0 || xx >= W) continue;
            int cov = 0;
            for (int j = 0; j < 4; j++) {
                int sy = (dy * 128 + j * 32) / h;
                if (sy > 127) sy = 127;
                const uint32_t *r = &rows[sy * 4];
                for (int i = 0; i < 4; i++) {
                    int sx = (dx * 128 + i * 32) / w;
                    if (sx > 127) sx = 127;
                    if (r[sx >> 5] & (1u << (31 - (sx & 31)))) cov++;
                }
            }
            if (cov == 0) continue;
            uint32_t *dst = (uint32_t *)fb + yy * W + xx;
            if (cov == 16) { *dst = color; continue; }
            uint32_t bg = *dst;
            uint32_t a = cov * 16;
            uint8_t dr = (uint8_t)((sr * a + ((bg >> 16) & 0xFF) * (255 - a)) >> 8);
            uint8_t dg = (uint8_t)((sg * a + ((bg >> 8) & 0xFF) * (255 - a)) >> 8);
            uint8_t db = (uint8_t)((sb * a + (bg & 0xFF) * (255 - a)) >> 8);
            *dst = (dr << 16) | (dg << 8) | db;
        }
    }
}

/* P18.5: 24x24 抗锯齿 alpha blit (0=透明 255=不透明; 目标色 alpha 混合 → 平滑边缘) */
void gfx64_blit_alpha24(int x, int y, int w, int h,
                        const uint8_t *alpha, uint32_t color)
{
    if (!gfx_initialized || !alpha || w <= 0 || h <= 0) return;
    uint8_t *fb = gfx64_get_framebuffer();
    int W = gfx_width, H = gfx_height;
    uint8_t cr = (color >> 16) & 0xFF, cg = (color >> 8) & 0xFF, cb = color & 0xFF;
    for (int dy = 0; dy < h; dy++) {
        int sy = dy * 24 / h;
        if (sy > 23) sy = 23;
        int yy = y + dy;
        if (yy < 0 || yy >= H) continue;
        const uint8_t *row = &alpha[sy * 24];
        for (int dx = 0; dx < w; dx++) {
            int sx = dx * 24 / w;
            if (sx > 23) sx = 23;
            int a = row[sx];
            if (!a) continue;
            int xx = x + dx;
            if (xx < 0 || xx >= W) continue;
            uint32_t *dst = (uint32_t *)fb + yy * W + xx;
            if (a == 255) { *dst = color; continue; }
            uint32_t cur = *dst;
            uint8_t dr = (cur >> 16) & 0xFF, dg = (cur >> 8) & 0xFF, db = cur & 0xFF;
            uint8_t nr = (uint8_t)((dr * (255 - a) + cr * a) / 255);
            uint8_t ng = (uint8_t)((dg * (255 - a) + cg * a) / 255);
            uint8_t nb = (uint8_t)((db * (255 - a) + cb * a) / 255);
            *dst = ((uint32_t)nr << 16) | ((uint32_t)ng << 8) | nb;
        }
    }
}

/* 不透明快速路径: 忽略 alpha 直接覆盖写。
 * 壁纸这类全屏不透明图每像素做 alpha 混合 + 除法在 QEMU 上慢到画不完一帧,
 * 表现为截图里的水平条纹(只刷了部分行)。 */
void gfx64_blit_rgba_opaque(int x, int y, int w, int h,
                            const uint8_t *rgba, int sw, int sh)
{
    if (!gfx_initialized || !rgba || w <= 0 || h <= 0 || sw <= 0 || sh <= 0) return;
    uint32_t *fb = (uint32_t *)gfx64_get_framebuffer();
    int W = gfx_width, H = gfx_height;
    for (int dy = 0; dy < h; dy++) {
        int sy = dy * sh / h;
        if (sy >= sh) sy = sh - 1;
        int yy = y + dy;
        if (yy < 0 || yy >= H) continue;
        const uint8_t *row = rgba + (uint32_t)sy * sw * 4;
        uint32_t *dstrow = fb + (uint32_t)yy * W;
        for (int dx = 0; dx < w; dx++) {
            int sx = dx * sw / w;
            if (sx >= sw) sx = sw - 1;
            int xx = x + dx;
            if (xx < 0 || xx >= W) continue;
            const uint8_t *p = row + (uint32_t)sx * 4;
            dstrow[xx] = 0xFF000000u | (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16);
        }
    }
}

void gfx64_blit_rgba(int x, int y, int w, int h,
                     const uint8_t *rgba, int sw, int sh)
{
    if (!gfx_initialized || !rgba || w <= 0 || h <= 0 || sw <= 0 || sh <= 0) return;
    uint8_t *fb;
    int W, H;
    /* 窗口 surface 渲染时, 位图必须和字体/图元一样落到 surface 并平移原点;
     * 否则会画到后台缓冲, 随后被 surface 合成覆盖, 表现为图片窗口全空白。 */
    if (g_rt_buf) {
        x -= g_rt_ox;
        y -= g_rt_oy;
        fb = g_rt_buf;
        W = g_rt_w;
        H = g_rt_h;
    } else {
        fb = gfx64_get_framebuffer();
        W = gfx_width;
        H = gfx_height;
    }
    for (int dy = 0; dy < h; dy++) {
        int sy = dy * sh / h;
        if (sy >= sh) sy = sh - 1;
        int yy = y + dy;
        if (yy < 0 || yy >= H) continue;
        for (int dx = 0; dx < w; dx++) {
            int sx = dx * sw / w;
            if (sx >= sw) sx = sw - 1;
            int xx = x + dx;
            if (xx < 0 || xx >= W) continue;
            const uint8_t *p = rgba + (sy * sw + sx) * 4;
            uint8_t a = p[3];
            if (a == 0) continue;
            uint32_t *dst = (uint32_t *)fb + yy * W + xx;
            uint32_t dr = (*dst >> 16) & 0xFF, dg = (*dst >> 8) & 0xFF, db = *dst & 0xFF;
            uint32_t sr = p[0], sg = p[1], sb = p[2];
            uint32_t r = (sr * a + dr * (255 - a)) / 255;
            uint32_t g = (sg * a + dg * (255 - a)) / 255;
            uint32_t b = (sb * a + db * (255 - a)) / 255;
            /* 帧缓冲字序为 0xXXBBGGRR: R 在低字节。PNG 解码输出 RGBA 字节序,
             * 这里必须按 R/G/B 写入, 不能按 0xRRGGBB 写, 否则红蓝互换。 */
            *dst = 0xFF000000u | (uint32_t)r | ((uint32_t)g << 8) | ((uint32_t)b << 16);
        }
    }
}

/* ============================================================================
 * V0.13.5 P2: 帧同步 / 垂直同步抽象
 * 参考 Linux DRM vblank 机制: 真机可挂到显示 IRQ/查询帧缓冲状态
 * QEMU display-none 下无 vblank 硬件, 提供空实现保证接口兼容
 * ==========================================================================*/
static int g_vsync_enabled = 0;

/* 启用/禁用垂直同步等待 */
void gfx64_vsync_enable(int enable)
{
    g_vsync_enabled = enable ? 1 : 0;
}
int gfx64_vsync_is_enabled(void) { return g_vsync_enabled; }

/* 等待垂直消隐期。真机: 等待显示控制器 VSYNC 位/IRQ;
 * QEMU(无真实硬件): 空转一小段让出, 防止紧循环占用 CPU */
void gfx64_vsync_wait(void)
{
    if (!g_vsync_enabled) return;
    /* 占位: 真机挂接显示 IRQ 或轮询 MMIO 的 VSYNC 状态位 */
    __asm__ volatile("pause");
}

/* 帧节流: 限制渲染频率, 返回 1=应渲染 0=跳过 (自适应省CPU) */
static uint64_t g_last_frame_ticks = 0;
int gfx64_frame_throttle(void)
{
    extern uint64_t pit64_get_ticks(void);
    uint64_t now = pit64_get_ticks();
    /* 目标帧间隔: 16ms (60fps); PIT 频率由内核决定 */
    if (now - g_last_frame_ticks < 2) return 0;
    g_last_frame_ticks = now;
    return 1;
}
