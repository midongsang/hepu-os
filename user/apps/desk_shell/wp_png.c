/* ============================================================================
 * HepuOS ring3 桌面 — 轻量 PNG 壁纸解码器
 *
 * 边界:
 *   - 只支持 8-bit 非隔行 PNG：灰度(0)/RGB(2)/索引色(3)/灰度+Alpha(4)/RGBA(6)；
 *   - 透明通道不参与合成，壁纸按不透明 RGB 使用；
 *   - 输出与解压缓冲区为静态数组（最大 1600x900），不依赖 malloc/libc；
 *   - zlib inflate 逻辑与 user/third_party/zlib/deflate.c 同源，去掉 malloc 依赖。
 * ========================================================================== */
#include "ulib.h"
#include "wp_png.h"

#define WP_RAW_MAX    (2 * 1024 * 1024)
#define WP_SCAN_MAX   (WP_PNG_MAX_W * WP_PNG_MAX_H * 4 + WP_PNG_MAX_H + 16)

static uint8_t g_wp_raw[WP_RAW_MAX];
static uint8_t g_wp_scan[WP_SCAN_MAX];

static uint32_t rd_be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static int chunk_is(const uint8_t *t, const char *s)
{
    return t[0] == (uint8_t)s[0] && t[1] == (uint8_t)s[1] &&
           t[2] == (uint8_t)s[2] && t[3] == (uint8_t)s[3];
}

/* ---- zlib/deflate inflate（去掉内部分配与 Adler 校验，PNG 只关心解压结果） ---- */
typedef struct {
    const uint8_t *data;
    uint32_t size;
    uint32_t byte_pos;
    uint32_t bit_pos;
} wp_bit_reader_t;

static void wp_br_init(wp_bit_reader_t *br, const uint8_t *data, uint32_t size)
{
    br->data = data;
    br->size = size;
    br->byte_pos = 0;
    br->bit_pos = 0;
}

static int wp_br_bit(wp_bit_reader_t *br)
{
    if (br->byte_pos >= br->size) return -1;
    int bit = (br->data[br->byte_pos] >> br->bit_pos) & 1;
    br->bit_pos++;
    if (br->bit_pos >= 8) {
        br->bit_pos = 0;
        br->byte_pos++;
    }
    return bit;
}

static uint32_t wp_br_bits(wp_bit_reader_t *br, int nbits)
{
    uint32_t v = 0;
    for (int i = 0; i < nbits; i++) {
        int bit = wp_br_bit(br);
        if (bit < 0) return 0xFFFFFFFFu;
        v |= (uint32_t)bit << i;
    }
    return v;
}

static void wp_br_align(wp_bit_reader_t *br)
{
    if (br->bit_pos > 0) {
        br->bit_pos = 0;
        br->byte_pos++;
    }
}

#define WP_HUFF_BITS 15
#define WP_HUFF_SYMS 288
typedef struct {
    int counts[WP_HUFF_BITS + 1];
    int symbols[WP_HUFF_SYMS];
} wp_huff_t;

static int wp_huff_build(wp_huff_t *t, const uint8_t *lengths, int num)
{
    for (int i = 0; i <= WP_HUFF_BITS; i++) t->counts[i] = 0;
    for (int i = 0; i < num; i++) {
        if (lengths[i] > WP_HUFF_BITS) return -1;
        t->counts[lengths[i]]++;
    }
    int offsets[WP_HUFF_BITS + 1];
    offsets[1] = 0;
    for (int bits = 1; bits < WP_HUFF_BITS; bits++)
        offsets[bits + 1] = offsets[bits] + t->counts[bits];
    for (int i = 0; i < num; i++) {
        if (lengths[i] > 0) t->symbols[offsets[lengths[i]]++] = i;
    }
    return 0;
}

static int wp_huff_decode(wp_bit_reader_t *br, const wp_huff_t *t)
{
    int code = 0, first = 0, index = 0;
    for (int bits = 1; bits <= WP_HUFF_BITS; bits++) {
        int bit = wp_br_bit(br);
        if (bit < 0) return -1;
        code = (code << 1) | bit;
        int count = t->counts[bits];
        if (count > 0 && code - first < count)
            return t->symbols[index + (code - first)];
        index += count;
        first += count;
        first <<= 1;
    }
    return -1;
}

static void wp_fixed_literal(wp_huff_t *t)
{
    uint8_t lengths[288];
    for (int i = 0; i <= 143; i++) lengths[i] = 8;
    for (int i = 144; i <= 255; i++) lengths[i] = 9;
    for (int i = 256; i <= 279; i++) lengths[i] = 7;
    for (int i = 280; i <= 287; i++) lengths[i] = 8;
    wp_huff_build(t, lengths, 288);
}

static void wp_fixed_distance(wp_huff_t *t)
{
    uint8_t lengths[30];
    for (int i = 0; i < 30; i++) lengths[i] = 5;
    wp_huff_build(t, lengths, 30);
}

static const int wp_len_base[29] = {
    3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
    35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258
};
static const int wp_len_extra[29] = {
    0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
    3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0
};
static const int wp_dist_base[30] = {
    1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
    257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145,
    8193, 12289, 16385, 24577
};
static const int wp_dist_extra[30] = {
    0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6,
    7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13
};
static const int wp_cl_order[19] = {
    16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15
};

static int wp_inflate_block(wp_bit_reader_t *br, const wp_huff_t *lit,
                            const wp_huff_t *dist, uint8_t *out,
                            uint32_t *out_pos, uint32_t out_cap)
{
    while (1) {
        int sym = wp_huff_decode(br, lit);
        if (sym < 0) return -1;
        if (sym < 256) {
            if (*out_pos >= out_cap) return -1;
            out[(*out_pos)++] = (uint8_t)sym;
        } else if (sym == 256) {
            return 0;
        } else if (sym >= 257 && sym <= 285) {
            int li = sym - 257;
            uint32_t len = (uint32_t)wp_len_base[li];
            if (wp_len_extra[li] > 0) {
                uint32_t e = wp_br_bits(br, wp_len_extra[li]);
                if (e == 0xFFFFFFFFu) return -1;
                len += e;
            }
            int ds = wp_huff_decode(br, dist);
            if (ds < 0 || ds >= 30) return -1;
            uint32_t d = (uint32_t)wp_dist_base[ds];
            if (wp_dist_extra[ds] > 0) {
                uint32_t e = wp_br_bits(br, wp_dist_extra[ds]);
                if (e == 0xFFFFFFFFu) return -1;
                d += e;
            }
            if (d > *out_pos) return -1;
            uint32_t src = *out_pos - d;
            for (uint32_t i = 0; i < len; i++) {
                if (*out_pos >= out_cap) return -1;
                out[*out_pos] = out[src + i];
                (*out_pos)++;
            }
        } else {
            return -1;
        }
    }
}

static int wp_inflate_fixed(wp_bit_reader_t *br, uint8_t *out,
                            uint32_t *out_pos, uint32_t out_cap)
{
    wp_huff_t lit, dist;
    wp_fixed_literal(&lit);
    wp_fixed_distance(&dist);
    return wp_inflate_block(br, &lit, &dist, out, out_pos, out_cap);
}

static int wp_inflate_stored(wp_bit_reader_t *br, uint8_t *out,
                             uint32_t *out_pos, uint32_t out_cap)
{
    wp_br_align(br);
    if (br->byte_pos + 4 > br->size) return -1;
    uint16_t len = (uint16_t)(br->data[br->byte_pos] |
                              (br->data[br->byte_pos + 1] << 8));
    uint16_t nlen = (uint16_t)(br->data[br->byte_pos + 2] |
                               (br->data[br->byte_pos + 3] << 8));
    br->byte_pos += 4;
    if ((uint16_t)(len + nlen) != 0xFFFFu) return -1;
    if (br->byte_pos + len > br->size) return -1;
    if (*out_pos + len > out_cap) return -1;
    for (uint32_t i = 0; i < len; i++) out[(*out_pos)++] = br->data[br->byte_pos++];
    return 0;
}

static int wp_inflate_dynamic(wp_bit_reader_t *br, uint8_t *out,
                              uint32_t *out_pos, uint32_t out_cap)
{
    uint32_t hlit = wp_br_bits(br, 5) + 257;
    uint32_t hdist = wp_br_bits(br, 5) + 1;
    uint32_t hclen = wp_br_bits(br, 4) + 4;
    if (hlit > 286 || hdist > 30 || hclen > 19) return -1;

    uint8_t cl_lens[19];
    for (int i = 0; i < 19; i++) cl_lens[i] = 0;
    for (uint32_t i = 0; i < hclen; i++) {
        uint32_t v = wp_br_bits(br, 3);
        if (v == 0xFFFFFFFFu) return -1;
        cl_lens[wp_cl_order[i]] = (uint8_t)v;
    }
    wp_huff_t cl_tab;
    if (wp_huff_build(&cl_tab, cl_lens, 19) != 0) return -1;

    uint8_t all[286 + 30];
    for (int i = 0; i < 286 + 30; i++) all[i] = 0;
    uint32_t total = hlit + hdist, idx = 0;
    while (idx < total) {
        int sym = wp_huff_decode(br, &cl_tab);
        if (sym < 0) return -1;
        if (sym < 16) {
            all[idx++] = (uint8_t)sym;
        } else if (sym == 16) {
            if (idx == 0) return -1;
            uint32_t rep = wp_br_bits(br, 2) + 3;
            uint8_t prev = all[idx - 1];
            for (uint32_t i = 0; i < rep && idx < total; i++) all[idx++] = prev;
        } else if (sym == 17) {
            uint32_t rep = wp_br_bits(br, 3) + 3;
            for (uint32_t i = 0; i < rep && idx < total; i++) all[idx++] = 0;
        } else if (sym == 18) {
            uint32_t rep = wp_br_bits(br, 7) + 11;
            for (uint32_t i = 0; i < rep && idx < total; i++) all[idx++] = 0;
        } else {
            return -1;
        }
    }
    wp_huff_t lit, dist;
    if (wp_huff_build(&lit, all, (int)hlit) != 0) return -1;
    if (wp_huff_build(&dist, all + hlit, (int)hdist) != 0) return -1;
    return wp_inflate_block(br, &lit, &dist, out, out_pos, out_cap);
}

static int wp_inflate_zlib(const uint8_t *in, uint32_t in_len,
                           uint8_t *out, uint32_t *out_len)
{
    if (!in || !out || !out_len || in_len < 6) return -1;
    uint8_t cmf = in[0], flg = in[1];
    if ((cmf & 0x0F) != 8) return -1;
    if ((cmf >> 4) > 7) return -1;
    if (flg & 0x20) return -1;
    if ((((uint32_t)cmf << 8) | flg) % 31 != 0) return -1;

    wp_bit_reader_t br;
    wp_br_init(&br, in + 2, in_len - 6);
    uint32_t pos = 0;
    int final = 0;
    while (!final) {
        int bfinal = wp_br_bit(&br);
        if (bfinal < 0) return -1;
        final = bfinal;
        uint32_t btype = wp_br_bits(&br, 2);
        if (btype == 0xFFFFFFFFu) return -1;
        int ret;
        if (btype == 0) ret = wp_inflate_stored(&br, out, &pos, *out_len);
        else if (btype == 1) ret = wp_inflate_fixed(&br, out, &pos, *out_len);
        else if (btype == 2) ret = wp_inflate_dynamic(&br, out, &pos, *out_len);
        else return -1;
        if (ret != 0) return -1;
    }
    *out_len = pos;
    return 0;
}

/* ---- PNG chunk 解析与行滤波 ---- */
static int paeth(int a, int b, int c)
{
    int p = a + b - c;
    int pa = p > a ? p - a : a - p;
    int pb = p > b ? p - b : b - p;
    int pc = p > c ? p - c : c - p;
    if (pa <= pb && pa <= pc) return a;
    if (pb <= pc) return b;
    return c;
}

int wp_png_decode_file(const char *path, wp_png_image_t *out)
{
    if (!path || !out) return -1;
    int fd = open(path, 0);
    if (fd < 0) return -1;
    int len = 0;
    while (len < WP_RAW_MAX) {
        int n = read(fd, g_wp_raw + len, (uint32_t)(WP_RAW_MAX - len));
        if (n <= 0) break;
        len += n;
    }
    close(fd);
    if (len <= 8 || len >= WP_RAW_MAX) return -1;
    static const uint8_t sig[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    for (int i = 0; i < 8; i++) if (g_wp_raw[i] != sig[i]) return -2;

    int width = 0, height = 0, channels = 0, ctype = -1;
    int saw_ihdr = 0, saw_iend = 0;
    uint32_t palette[256];
    int palette_count = 0;
    uint32_t idat_len = 0;
    uint32_t p = 8;
    while (p + 12 <= (uint32_t)len) {
        uint32_t clen = rd_be32(g_wp_raw + p);
        const uint8_t *type = g_wp_raw + p + 4;
        const uint8_t *data = g_wp_raw + p + 8;
        if (clen > (uint32_t)len - p - 12) return -2;
        if (chunk_is(type, "IHDR")) {
            if (clen != 13) return -2;
            width = (int)rd_be32(data);
            height = (int)rd_be32(data + 4);
            int depth = data[8], ct = data[9], comp = data[10];
            int filt = data[11], inter = data[12];
            if (depth != 8 || comp != 0 || filt != 0 || inter != 0) return -2;
            if (width < 1 || height < 1 ||
                width > WP_PNG_MAX_W || height > WP_PNG_MAX_H) return -2;
            if (ct == 0 || ct == 3) channels = 1;
            else if (ct == 2) channels = 3;
            else if (ct == 4) channels = 2;
            else if (ct == 6) channels = 4;
            else return -2;
            ctype = ct;
            saw_ihdr = 1;
        } else if (chunk_is(type, "PLTE")) {
            if ((clen % 3) != 0 || clen > 768) return -2;
            palette_count = (int)(clen / 3);
            for (int i = 0; i < palette_count; i++) {
                palette[i] = ((uint32_t)data[i * 3] << 16) |
                             ((uint32_t)data[i * 3 + 1] << 8) |
                             (uint32_t)data[i * 3 + 2];
            }
        } else if (chunk_is(type, "IDAT")) {
            if (!saw_ihdr) return -2;
            if (idat_len + clen > WP_RAW_MAX) return -2;
            memmove(g_wp_raw + idat_len, data, clen);
            idat_len += clen;
        } else if (chunk_is(type, "IEND")) {
            saw_iend = 1;
            break;
        }
        p += 12 + clen;
    }
    if (!saw_ihdr || !saw_iend || idat_len < 6) return -2;
    if (ctype == 3 && palette_count == 0) return -2;

    uint32_t stride = (uint32_t)width * (uint32_t)channels;
    uint32_t scan_len = (stride + 1u) * (uint32_t)height;
    if (scan_len > WP_SCAN_MAX) return -2;
    uint32_t out_len = scan_len;
    if (wp_inflate_zlib(g_wp_raw, idat_len, g_wp_scan, &out_len) != 0) return -3;
    if (out_len != scan_len) return -3;

    int bpp = channels;
    for (int y = 0; y < height; y++) {
        uint8_t *row = g_wp_scan + (uint32_t)y * (stride + 1u);
        uint8_t ft = row[0];
        uint8_t *d = row + 1;
        const uint8_t *prev = y > 0 ? g_wp_scan + (uint32_t)(y - 1) * (stride + 1u) + 1 : 0;
        if (ft > 4) return -3;
        for (uint32_t i = 0; i < stride; i++) {
            int a = i >= (uint32_t)bpp ? d[i - bpp] : 0;
            int b = prev ? prev[i] : 0;
            int c = (prev && i >= (uint32_t)bpp) ? prev[i - bpp] : 0;
            int pred = 0;
            if (ft == 1) pred = a;
            else if (ft == 2) pred = b;
            else if (ft == 3) pred = (a + b) >> 1;
            else if (ft == 4) pred = paeth(a, b, c);
            d[i] = (uint8_t)((d[i] + pred) & 0xFF);
        }
    }
    /* 去掉每行的滤波字节，令像素按 stride 紧密排列。 */
    for (int y = 0; y < height; y++) {
        uint8_t *dst = g_wp_scan + (uint32_t)y * stride;
        uint8_t *src = g_wp_scan + (uint32_t)y * (stride + 1u) + 1;
        memmove(dst, src, stride);
    }

    out->width = width;
    out->height = height;
    out->channels = channels;
    out->color_type = ctype;
    out->stride = (int)stride;
    out->pixels = g_wp_scan;
    out->palette_count = palette_count;
    for (int i = 0; i < palette_count; i++) out->palette[i] = palette[i];
    return 0;
}

uint32_t wp_png_rgb_at(const wp_png_image_t *img, int x, int y)
{
    if (!img || !img->pixels) return 0;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x >= img->width) x = img->width - 1;
    if (y >= img->height) y = img->height - 1;
    const uint8_t *row = img->pixels + (uint32_t)y * (uint32_t)img->stride;
    if (img->color_type == 2 || img->color_type == 6) {
        const uint8_t *p = row + x * img->channels;
        return ((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | p[2];
    }
    if (img->color_type == 3) {
        uint32_t idx = row[x];
        return idx < (uint32_t)img->palette_count ? img->palette[idx] : 0;
    }
    uint32_t v = row[x * img->channels];
    return (v << 16) | (v << 8) | v;
}