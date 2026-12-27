/* ring3 JPEG 解码器（P2-1b）：供 desk_shell 壁纸与 files_gui 缩略图/查看器共用。 */
#include "ulib.h"
#include "wp_jpeg.h"

extern int wpj_stb_decode(const unsigned char *data, int len, int *w, int *h, void **pixels);
extern const char *wpj_stb_fail(void);

#define WP_JPEG_ARENA_BYTES (16u * 1024u * 1024u)
#define WP_JPEG_FILE_MAX    (2u * 1024u * 1024u)
#define WP_JPEG_MAX_W       1600
#define WP_JPEG_MAX_H       900

static uint8_t *g_arena;
static uint32_t g_arena_cap;
static uint32_t g_arena_used;
static uint8_t g_raw[WP_JPEG_FILE_MAX];
static char g_fail[96];

static void set_fail(const char *a, const char *b)
{
    int n = 0;
    while (a && a[n] && n < 70) { g_fail[n] = a[n]; n++; }
    int k = 0;
    while (b && b[k] && n < 94) { g_fail[n++] = b[k++]; }
    g_fail[n] = 0;
}


static int arena_init(void)
{
    if (g_arena) return 0;
    uint64_t cur = (uint64_t)syscall1(SYS_BRK, 0);
    uint64_t base = (cur + 4095ULL) & ~4095ULL;
    uint64_t end = base + (uint64_t)WP_JPEG_ARENA_BYTES;
    uint64_t nb = (uint64_t)syscall1(SYS_BRK, end);
    if ((int64_t)nb < 0 || nb < end) return -1;
    g_arena = (uint8_t *)(uintptr_t)base;
    g_arena_cap = WP_JPEG_ARENA_BYTES;
    g_arena_used = 0;
    return 0;
}

void *wpj_alloc(size_t n)
{
    if (arena_init() != 0) return NULL;
    uint32_t need = (uint32_t)((n + 15u) & ~15u);
    if (need < n) return NULL;
    if (g_arena_used + need > g_arena_cap) return NULL;
    void *p = g_arena + g_arena_used;
    g_arena_used += need;
    return p;
}

void wpj_free(void *p) { (void)p; }

void *wpj_realloc_sized(void *p, size_t oldsz, size_t newsz)
{
    if (!p) return wpj_alloc(newsz);
    if (newsz <= oldsz) return p;
    void *np = wpj_alloc(newsz);
    if (!np) return NULL;
    memcpy(np, p, oldsz);
    return np;
}

static int raw_is_jpeg(const uint8_t *b, int n)
{
    return n >= 3 && b[0] == 0xFF && b[1] == 0xD8 && b[2] == 0xFF;
}

int wp_jpeg_decode_file(const char *path, wp_jpeg_image_t *out)
{
    if (!path || !out) return -1;
    out->width = 0; out->height = 0; out->pixels = NULL;
    int fd = open(path, 0);
    if (fd < 0) {
        set_fail("open failed: ", path);
        return -1;
    }
    int total = 0;
    while (total < (int)WP_JPEG_FILE_MAX) {
        int n = read(fd, g_raw + total, (unsigned int)(WP_JPEG_FILE_MAX - (unsigned int)total));
        if (n <= 0) break;
        total += n;
    }
    if (total >= (int)WP_JPEG_FILE_MAX) {
        uint8_t extra = 0;
        if (read(fd, &extra, 1) > 0) {
            close(fd);
            set_fail("file too large", "");
            return -1;
        }
    }
    close(fd);
    if (!raw_is_jpeg(g_raw, total)) {
        set_fail("not a JPEG stream", "");
        return -2;
    }
    if (arena_init() != 0) {
        set_fail("arena alloc failed", "");
        return -1;
    }
    g_arena_used = 0;
    int w = 0, h = 0;
    void *px = NULL;
    if (!wpj_stb_decode(g_raw, total, &w, &h, &px) || !px) {
        set_fail("stb: ", wpj_stb_fail());
        return -2;
    }
    if (w <= 0 || h <= 0 || w > WP_JPEG_MAX_W || h > WP_JPEG_MAX_H) {
        set_fail("dimensions exceed max", "");
        return -3;
    }
    out->width = w;
    out->height = h;
    out->pixels = (const uint8_t *)px;
    printf("[WP-JPEG] decoded file=%s %dx%d arena=%dKB\n", path, w, h, (int)(g_arena_used / 1024u));
    return 0;
}

uint32_t wp_jpeg_rgb_at(const wp_jpeg_image_t *img, int x, int y)
{
    if (!img || !img->pixels || x < 0 || y < 0 || x >= img->width || y >= img->height) return 0;
    const uint8_t *p = img->pixels + ((uint32_t)y * (uint32_t)img->width + (uint32_t)x) * 4u;
    return ((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | (uint32_t)p[2];
}
