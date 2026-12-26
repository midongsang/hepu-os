/* hug v0.3 - HepuOS .hug pack/unpack/info/verify/install (native C, static musl).
 * Reads HUG0/HUG1/HUG2/HUG3 for compatibility; writes HUG3 when manifest_version=1,
 * otherwise HUG2 (uncompressed resources). */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <fcntl.h>
#include <dirent.h>
#include <sys/stat.h>
#include <sys/wait.h>

#define HUG_VERSION_STR "0.3.0"
#define H2_HEADER_SIZE 64
#define HUG_MAX_FILE (64u * 1024u * 1024u)

typedef struct {
    uint16_t version, flags;
    uint32_t manifest_offset, manifest_size;
    uint32_t elf_offset, elf_size;
    uint32_t resources_offset, resources_size;
    uint32_t signature_offset, signature_size;
    uint32_t header_size, abi_version;
    uint32_t flags2, resources_raw_size, manifest_crc32, reserved;
} hug2_hdr_t;

typedef struct {
    uint16_t name_len;
    uint32_t data_len;
    const uint8_t *name;
    const uint8_t *data;
} hug_res_t;

static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static uint32_t rd32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static uint64_t rd64(const uint8_t *p) {
    return (uint64_t)rd32(p) | ((uint64_t)rd32(p + 4) << 32);
}
static void wr16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void wr32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}

static uint32_t crc32_ieee(const uint8_t *data, size_t len)
{
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; i++) {
        crc ^= data[i];
        for (int b = 0; b < 8; b++)
            crc = (crc >> 1) ^ (0xEDB88320u & (uint32_t)-(int32_t)(crc & 1u));
    }
    return ~crc;
}

static uint8_t *load_file(const char *path, size_t *out_len)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0) return NULL;
    size_t cap = 4096, len = 0;
    uint8_t *buf = (uint8_t *)malloc(cap);
    if (!buf) { close(fd); return NULL; }
    for (;;) {
        if (len == cap) {
            if (cap >= HUG_MAX_FILE) { free(buf); close(fd); errno = EFBIG; return NULL; }
            cap *= 2;
            if (cap > HUG_MAX_FILE) cap = HUG_MAX_FILE;
            uint8_t *nb = (uint8_t *)realloc(buf, cap);
            if (!nb) { free(buf); close(fd); return NULL; }
            buf = nb;
        }
        ssize_t r = read(fd, buf + len, cap - len);
        if (r < 0) {
            if (errno == EINTR) continue;
            free(buf); close(fd); return NULL;
        }
        if (r == 0) break;
        len += (size_t)r;
    }
    close(fd);
    *out_len = len;
    return buf;
}

static int write_all(int fd, const void *data, size_t len)
{
    const uint8_t *p = (const uint8_t *)data;
    size_t off = 0;
    while (off < len) {
        ssize_t w = write(fd, p + off, len - off);
        if (w < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (w == 0) return -1;
        off += (size_t)w;
    }
    return 0;
}

static int write_file_mode(const char *path, const void *data, size_t len, mode_t mode)
{
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, mode);
    if (fd < 0) return -1;
    int rc = write_all(fd, data, len);
    if (rc == 0) {
        if (fsync(fd) < 0 && errno != EINVAL && errno != ENOSYS && errno != EROFS) rc = -1;
    }
    close(fd);
    if (rc == 0) chmod(path, mode);
    return rc;
}

/* Best-effort directory fsync: ext2 on HepuOS may not support fsync on dirs. */
static void sync_dir_path(const char *path)
{
    int fd = open(path, O_RDONLY);
    if (fd >= 0) { fsync(fd); close(fd); }
}

static int mkdir_p(const char *path)
{
    char tmp[512];
    size_t n = strlen(path);
    if (!n || n >= sizeof(tmp)) return -1;
    memcpy(tmp, path, n + 1);
    if (tmp[n - 1] == '/') tmp[n - 1] = 0;
    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = 0;
            if (mkdir(tmp, 0755) < 0 && errno != EEXIST) return -1;
            *p = '/';
        }
    }
    if (mkdir(tmp, 0755) < 0 && errno != EEXIST) return -1;
    return 0;
}

static int path_parent_mkdir(const char *path)
{
    char tmp[512];
    size_t n = strlen(path);
    if (!n || n >= sizeof(tmp)) return -1;
    memcpy(tmp, path, n + 1);
    char *slash = strrchr(tmp, '/');
    if (!slash || slash == tmp) return 0;
    *slash = 0;
    return mkdir_p(tmp);
}

static int safe_relpath(const char *s)
{
    if (!s || !s[0] || s[0] == '/') return 0;
    size_t n = strlen(s);
    if (n >= 256) return 0;
    const char *p = s;
    while (*p) {
        const char *e = p;
        while (*e && *e != '/') e++;
        size_t cl = (size_t)(e - p);
        if (cl == 0) return 0;
        if (cl == 1 && p[0] == '.') return 0;
        if (cl == 2 && p[0] == '.' && p[1] == '.') return 0;
        if (*e == '/') p = e + 1; else break;
    }
    return 1;
}

static int safe_app_id(const char *s)
{
    if (!s || !s[0] || strlen(s) > 128) return 0;
    for (const char *p = s; *p; p++) {
        char c = *p;
        int ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                 (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-';
        if (!ok) return 0;
    }
    return 1;
}

/* ---------- minimal JSON string lookup ---------- */
static int json_find_string(const char *json, size_t json_len, const char *key,
                            char *out, size_t cap)
{
    char pat[128];
    if (strlen(key) + 3 >= sizeof(pat)) return -1;
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    size_t patlen = strlen(pat);
    size_t i = 0;
    while (i + patlen <= json_len) {
        if (!memcmp(json + i, pat, patlen)) {
            size_t p = i + patlen;
            while (p < json_len && (json[p] == ' ' || json[p] == '\t' || json[p] == '\r' || json[p] == '\n')) p++;
            if (p >= json_len || json[p] != ':') { i++; continue; }
            p++;
            while (p < json_len && (json[p] == ' ' || json[p] == '\t' || json[p] == '\r' || json[p] == '\n')) p++;
            if (p >= json_len || json[p] != '"') { i++; continue; }
            p++;
            size_t o = 0;
            while (p < json_len && json[p] != '"') {
                char c = json[p++];
                if (c == '\\' && p < json_len) {
                    char e = json[p++];
                    if (e == 'n') c = '\n';
                    else if (e == 't') c = '\t';
                    else if (e == 'r') c = '\r';
                    else c = e;
                }
                if (o + 1 < cap) out[o++] = c; else return -1;
            }
            if (p >= json_len || json[p] != '"') return -1;
            out[o] = 0;
            return 0;
        }
        i++;
    }
    return -1;
}

static int json_looks_valid(const uint8_t *data, uint32_t len)
{
    uint32_t i = 0;
    while (i < len && (data[i] == ' ' || data[i] == '\t' || data[i] == '\r' || data[i] == '\n')) i++;
    if (i >= len || data[i] != '{') return 0;
    while (len > 0 && (data[len - 1] == ' ' || data[len - 1] == '\t' || data[len - 1] == '\r' || data[len - 1] == '\n')) len--;
    return len > 0 && data[len - 1] == '}';
}

/* ---------- RFC1951 inflate (from kernel png64, self-contained) ---------- */
#define MAXBITS 15
#define MAXLCODES 286
#define MAXDCODES 30
#define MAXCODES (MAXLCODES + MAXDCODES)
#define FIXLCODES 288

typedef struct {
    const uint8_t *in;
    uint32_t inlen, incnt, inpos;
    uint8_t *out;
    uint32_t outlen, outcnt;
    int err;
} inf_t;

typedef struct {
    uint16_t counts[MAXBITS + 1];
    uint16_t symbols[MAXCODES];
} huff_t;

static int inf_bits(inf_t *s, int need)
{
    int val = 0;
    for (int i = 0; i < need; i++) {
        if (s->inpos >= 8) { s->inpos = 0; s->incnt++; }
        if (s->incnt >= s->inlen) { s->err = 1; return 0; }
        val |= ((s->in[s->incnt] >> s->inpos) & 1) << i;
        s->inpos++;
    }
    return val;
}

static int inf_stored(inf_t *s)
{
    s->inpos = 0;
    s->incnt++;
    if (s->incnt + 4 > s->inlen) { s->err = 1; return -1; }
    uint32_t n = s->in[s->incnt] | (s->in[s->incnt + 1] << 8);
    uint32_t nlen = s->in[s->incnt + 2] | (s->in[s->incnt + 3] << 8);
    s->incnt += 4;
    if ((n ^ 0xFFFFu) != nlen) { s->err = 1; return -1; }
    if (s->incnt + n > s->inlen) { s->err = 1; return -1; }
    if (s->outcnt + n > s->outlen) { s->err = 1; return -1; }
    memcpy(s->out + s->outcnt, s->in + s->incnt, n);
    s->outcnt += n;
    s->incnt += n;
    return 0;
}

static void huff_build(huff_t *h, const uint8_t *lens, int n)
{
    int offs[MAXBITS + 1];
    for (int i = 0; i <= MAXBITS; i++) h->counts[i] = 0;
    for (int i = 0; i < n; i++) h->counts[lens[i]]++;
    h->counts[0] = 0;
    offs[0] = 0;
    for (int i = 1; i <= MAXBITS; i++) offs[i] = offs[i - 1] + h->counts[i - 1];
    for (int i = 0; i < n; i++)
        if (lens[i]) h->symbols[offs[lens[i]]++] = (uint16_t)i;
}

static int huff_decode(inf_t *s, const huff_t *h)
{
    int code = 0, first = 0, index = 0;
    for (int len = 1; len <= MAXBITS; len++) {
        code |= inf_bits(s, 1);
        if (s->err) return -1;
        int count = h->counts[len];
        if (code - first < count) return h->symbols[index + (code - first)];
        index += count;
        first += count;
        first <<= 1;
        code <<= 1;
    }
    return -1;
}

static const uint16_t len_base[29] = {
    3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,
    35,43,51,59,67,83,99,115,131,163,195,227,258
};
static const uint8_t len_extra[29] = {
    0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0
};
static const uint16_t dist_base[30] = {
    1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,
    257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577
};
static const uint8_t dist_extra[30] = {
    0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13
};

static int inf_codes(inf_t *s, const huff_t *lencode, const huff_t *distcode)
{
    for (;;) {
        int sym = huff_decode(s, lencode);
        if (sym < 0) return -1;
        if (sym < 256) {
            if (s->outcnt >= s->outlen) { s->err = 1; return -1; }
            s->out[s->outcnt++] = (uint8_t)sym;
        } else if (sym == 256) {
            return 0;
        } else {
            sym -= 257;
            if (sym >= 29) return -1;
            int len = len_base[sym] + inf_bits(s, len_extra[sym]);
            int dsym = huff_decode(s, distcode);
            if (dsym < 0 || dsym >= 30) return -1;
            int dist = dist_base[dsym] + inf_bits(s, dist_extra[dsym]);
            if (s->err) return -1;
            if ((uint32_t)dist > s->outcnt) return -1;
            if (s->outcnt + (uint32_t)len > s->outlen) { s->err = 1; return -1; }
            for (int i = 0; i < len; i++) {
                s->out[s->outcnt] = s->out[s->outcnt - dist];
                s->outcnt++;
            }
        }
    }
}

static int inf_fixed(inf_t *s)
{
    uint8_t lens[FIXLCODES + MAXDCODES];
    uint32_t i;
    for (i = 0; i < 144; i++) lens[i] = 8;
    for (; i < 256; i++) lens[i] = 9;
    for (; i < 280; i++) lens[i] = 7;
    for (; i < FIXLCODES; i++) lens[i] = 8;
    for (i = 0; i < MAXDCODES; i++) lens[FIXLCODES + i] = 5;
    huff_t lencode, distcode;
    huff_build(&lencode, lens, FIXLCODES);
    huff_build(&distcode, lens + FIXLCODES, MAXDCODES);
    return inf_codes(s, &lencode, &distcode);
}

static const int clc_order[19] = {16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15};

static int inf_dynamic(inf_t *s)
{
    uint8_t lens[MAXCODES];
    int nlen = inf_bits(s, 5) + 257;
    int ndist = inf_bits(s, 5) + 1;
    int ncode = inf_bits(s, 4) + 4;
    if (s->err || nlen > MAXLCODES || ndist > MAXDCODES) return -1;
    uint8_t clens[19];
    memset(clens, 0, sizeof(clens));
    for (int i = 0; i < ncode; i++) clens[clc_order[i]] = (uint8_t)inf_bits(s, 3);
    if (s->err) return -1;
    huff_t clcode;
    huff_build(&clcode, clens, 19);
    int idx = 0;
    while (idx < nlen + ndist) {
        int sym = huff_decode(s, &clcode);
        if (sym < 0) return -1;
        if (sym < 16) {
            lens[idx++] = (uint8_t)sym;
        } else {
            int rep, val = 0;
            if (sym == 16) {
                if (idx == 0) return -1;
                val = lens[idx - 1];
                rep = 3 + inf_bits(s, 2);
            } else if (sym == 17) {
                rep = 3 + inf_bits(s, 3);
            } else {
                rep = 11 + inf_bits(s, 7);
            }
            if (s->err || idx + rep > nlen + ndist) return -1;
            while (rep--) lens[idx++] = (uint8_t)val;
        }
    }
    if (lens[256] == 0) return -1;
    huff_t lencode, distcode;
    huff_build(&lencode, lens, nlen);
    huff_build(&distcode, lens + nlen, ndist);
    return inf_codes(s, &lencode, &distcode);
}

static int inflate_zlib(const uint8_t *src, uint32_t srclen,
                        uint8_t *dst, uint32_t dstcap, uint32_t *dstlen)
{
    if (srclen < 2 || !dst) return -1;
    if ((src[0] & 0x0F) != 8 || (src[0] >> 4) > 7) return -1;
    if ((((uint32_t)src[0] << 8) | src[1]) % 31 != 0) return -1;
    if (src[1] & 0x20) return -1;
    inf_t s;
    memset(&s, 0, sizeof(s));
    s.in = src + 2;
    s.inlen = srclen - 2;
    s.out = dst;
    s.outlen = dstcap;
    int last;
    do {
        last = inf_bits(&s, 1);
        int type = inf_bits(&s, 2);
        if (s.err) return -1;
        if (type == 0) { if (inf_stored(&s) < 0) return -1; }
        else if (type == 1) { if (inf_fixed(&s) < 0) return -1; }
        else if (type == 2) { if (inf_dynamic(&s) < 0) return -1; }
        else return -1;
    } while (!last);
    *dstlen = s.outcnt;
    return 0;
}

/* ---------- ELF inspection ---------- */
static int elf_inspect(const uint8_t *e, size_t sz, char *abi, size_t abicap,
                       char *typ, size_t typcap, uint64_t *entry_out)
{
    if (!e || sz < 64) return -1;
    if (e[0] != 0x7f || e[1] != 'E' || e[2] != 'L' || e[3] != 'F') return -1;
    if (e[4] != 2 || e[5] != 1) return -1; /* ELF64 little-endian */
    uint16_t et = rd16(e + 16);
    uint16_t em = rd16(e + 18);
    if (em != 62 && em != 183) return -1; /* x86_64 (62) 或 aarch64 (183)——M3-A2：供赫普服务安卓端 arm64 包打包 */
    uint64_t entry = rd64(e + 24);
    uint64_t phoff = rd64(e + 32);
    uint16_t phent = rd16(e + 54);
    uint16_t phnum = rd16(e + 56);
    if (phent < 56 || phoff > sz || (uint64_t)phnum * phent > sz - phoff) return -1;
    int has_interp = 0, has_gnu = 0, has_load = 0;
    uint64_t base = 0;
    for (int i = 0; i < phnum; i++) {
        const uint8_t *ph = e + phoff + (uint64_t)i * phent;
        uint32_t ptype = rd32(ph);
        uint64_t poff = rd64(ph + 8);
        uint64_t pvaddr = rd64(ph + 16);
        uint64_t pfilesz = rd64(ph + 32);
        if (ptype == 3) has_interp = 1;
        if (ptype == 1) {
            if (!has_load || pvaddr < base) base = pvaddr;
            has_load = 1;
        }
        if (ptype == 4 && poff <= sz && pfilesz <= sz - poff) {
            const uint8_t *n = e + poff;
            size_t left = (size_t)pfilesz;
            while (left >= 12) {
                uint32_t namesz = rd32(n), descsz = rd32(n + 4), ntype = rd32(n + 8);
                size_t hdr = 12;
                if ((uint64_t)namesz > left - hdr) break;
                const uint8_t *nm = n + hdr;
                size_t desc_off = hdr + ((namesz + 3u) & ~3u);
                if (desc_off > left) break;
                if (ntype == 1 && namesz >= 4 && !memcmp(nm, "GNU", 3) && nm[3] == 0) has_gnu = 1;
                size_t step = desc_off + ((descsz + 3u) & ~3u);
                if (step == 0 || step > left) break;
                n += step;
                left -= step;
            }
        }
    }
    int compat = has_interp || has_gnu || et == 3 || (has_load && base && (base < 0x40000000ULL || base >= 0x50000000ULL));
    if (abi) snprintf(abi, abicap, "%s", compat ? "linux-compat" : "native");
    if (typ) snprintf(typ, typcap, "%s", et == 2 ? "ET_EXEC" : (et == 3 ? "ET_DYN" : "ET_OTHER"));
    if (entry_out) *entry_out = entry;
    return 0;
}

/* ---------- header parse/verify ---------- */
static int parse_hug2(const uint8_t *d, size_t sz, hug2_hdr_t *h)
{
    if (sz < H2_HEADER_SIZE || memcmp(d, "HUG2", 4)) return -1;
    h->version = rd16(d + 4);
    h->flags = rd16(d + 6);
    h->manifest_offset = rd32(d + 8);
    h->manifest_size = rd32(d + 12);
    h->elf_offset = rd32(d + 16);
    h->elf_size = rd32(d + 20);
    h->resources_offset = rd32(d + 24);
    h->resources_size = rd32(d + 28);
    h->signature_offset = rd32(d + 32);
    h->signature_size = rd32(d + 36);
    h->header_size = rd32(d + 40);
    h->abi_version = rd32(d + 44);
    h->flags2 = rd32(d + 48);
    h->resources_raw_size = rd32(d + 52);
    h->manifest_crc32 = rd32(d + 56);
    h->reserved = rd32(d + 60);
    return 0;
}

static int parse_res_records(const uint8_t *raw, uint32_t len,
                             hug_res_t *recs, int maxrecs, int *nrecs)
{
    if (!raw) return -1;
    uint32_t pos = 0;
    int n = 0;
    while (pos < len) {
        if (len - pos < 2) return -1;
        uint16_t nl = rd16(raw + pos); pos += 2;
        if (nl == 0 || nl >= 256 || len - pos < (uint32_t)nl + 4) return -1;
        char name[256];
        memcpy(name, raw + pos, nl); name[nl] = 0;
        if (!safe_relpath(name)) return -1;
        const uint8_t *np = raw + pos; pos += nl;
        uint32_t dl = rd32(raw + pos); pos += 4;
        if (len - pos < dl) return -1;
        const uint8_t *dp = raw + pos; pos += dl;
        for (int i = 0; i < n; i++) {
            if (recs && recs[i].name_len == nl && !memcmp(recs[i].name, np, nl)) return -1;
        }
        if (recs && n >= maxrecs) return -1;
        if (recs) {
            recs[n].name_len = nl;
            recs[n].data_len = dl;
            recs[n].name = np;
            recs[n].data = dp;
        }
        n++;
    }
    if (nrecs) *nrecs = n;
    return 0;
}

static int verify_hug2(const uint8_t *d, size_t sz, hug2_hdr_t *hout, int verbose,
                       uint8_t **res_raw_out, uint32_t *res_raw_len_out,
                       hug_res_t *recs, int maxrecs, int *nrecs)
{
    hug2_hdr_t h;
    if (parse_hug2(d, sz, &h) < 0) { fprintf(stderr, "hug: not HUG2\n"); return -1; }
    if (h.version != 2) { fprintf(stderr, "hug: bad HUG2 version %u\n", h.version); return -1; }
    if (h.header_size != H2_HEADER_SIZE) { fprintf(stderr, "hug: bad header_size\n"); return -1; }
    if (h.abi_version != 1) { fprintf(stderr, "hug: unsupported abi_version %u\n", h.abi_version); return -1; }
    if (h.reserved != 0 || (h.flags2 & ~1u)) { fprintf(stderr, "hug: reserved fields nonzero\n"); return -1; }
    if (h.manifest_offset < H2_HEADER_SIZE || (h.manifest_offset & 7u) || h.manifest_size == 0 ||
        h.manifest_offset > sz || h.manifest_size > sz - h.manifest_offset) {
        fprintf(stderr, "hug: invalid manifest segment\n"); return -1;
    }
    uint64_t end = (uint64_t)h.manifest_offset + h.manifest_size;
    if (h.elf_size) {
        if (!h.elf_offset || (h.elf_offset & 7u) || h.elf_offset < end ||
            h.elf_offset > sz || h.elf_size > sz - h.elf_offset) {
            fprintf(stderr, "hug: invalid elf segment\n"); return -1;
        }
        end = (uint64_t)h.elf_offset + h.elf_size;
    }
    if (h.resources_size) {
        if (!h.resources_offset || (h.resources_offset & 7u) || h.resources_offset < end ||
            h.resources_offset > sz || h.resources_size > sz - h.resources_offset) {
            fprintf(stderr, "hug: invalid resources segment\n"); return -1;
        }
        end = (uint64_t)h.resources_offset + h.resources_size;
    }
    if (h.signature_size) {
        if (h.signature_size != 64 || !h.signature_offset || (h.signature_offset & 7u) ||
            h.signature_offset < end || h.signature_offset > sz || h.signature_size > sz - h.signature_offset) {
            fprintf(stderr, "hug: invalid signature segment\n"); return -1;
        }
    }
    const uint8_t *mf = d + h.manifest_offset;
    uint32_t calc_crc = crc32_ieee(mf, h.manifest_size);
    if (calc_crc != h.manifest_crc32) {
        fprintf(stderr, "hug: manifest CRC32 mismatch (got %08x want %08x)\n", calc_crc, h.manifest_crc32);
        return -1;
    }
    if (!json_looks_valid(mf, h.manifest_size)) { fprintf(stderr, "hug: invalid manifest JSON\n"); return -1; }
    char val[256];
    if (json_find_string((const char *)mf, h.manifest_size, "app_id", val, sizeof(val)) < 0 || !safe_app_id(val)) {
        fprintf(stderr, "hug: manifest missing/invalid app_id\n"); return -1;
    }
    if (json_find_string((const char *)mf, h.manifest_size, "abi", val, sizeof(val)) < 0 ||
        (strcmp(val, "hepu-elf64") && strcmp(val, "web"))) {
        fprintf(stderr, "hug: manifest invalid abi\n"); return -1;
    }
    if (h.elf_size) {
        if (h.elf_offset + h.elf_size > sz || elf_inspect(d + h.elf_offset, h.elf_size, NULL, 0, NULL, 0, NULL) < 0) {
            fprintf(stderr, "hug: invalid ELF64 payload\n"); return -1;
        }
        if (json_find_string((const char *)mf, h.manifest_size, "entry", val, sizeof(val)) < 0 || !safe_relpath(val)) {
            fprintf(stderr, "hug: manifest missing/invalid entry\n"); return -1;
        }
    }
    uint8_t *res_raw = NULL;
    uint32_t res_raw_len = 0;
    if (h.resources_size) {
        if (h.flags2 & 1u) {
            if (h.resources_raw_size == 0 || h.resources_raw_size > HUG_MAX_FILE) {
                fprintf(stderr, "hug: bad resources_raw_size\n"); return -1;
            }
            res_raw = (uint8_t *)malloc(h.resources_raw_size);
            if (!res_raw) return -1;
            uint32_t got = 0;
            if (inflate_zlib(d + h.resources_offset, h.resources_size, res_raw, h.resources_raw_size, &got) < 0 ||
                got != h.resources_raw_size) {
                fprintf(stderr, "hug: resource zlib inflate failed\n"); free(res_raw); return -1;
            }
            res_raw_len = got;
        } else {
            if (h.resources_raw_size != h.resources_size) {
                fprintf(stderr, "hug: resources_raw_size mismatch\n"); return -1;
            }
            res_raw = (uint8_t *)(d + h.resources_offset);
            res_raw_len = h.resources_size;
        }
        if (parse_res_records(res_raw, res_raw_len, recs, maxrecs, nrecs) < 0) {
            fprintf(stderr, "hug: malformed resource records\n");
            if (h.flags2 & 1u) free(res_raw);
            return -1;
        }
    } else if (nrecs) *nrecs = 0;

    if ((h.flags2 & 1u) && res_raw && !res_raw_out) free(res_raw);
    if (hout) *hout = h;
    if (res_raw_out) *res_raw_out = res_raw;
    if (res_raw_len_out) *res_raw_len_out = res_raw_len;
    if (verbose) fprintf(stderr, "hug: verify HUG2 structural+CRC+ELF+resources OK\n");
    return 0;
}

static int verify_hug1(const uint8_t *d, size_t sz, int verbose,
                       uint8_t **manifest_out, uint32_t *manifest_len_out,
                       uint8_t **payload_out, uint32_t *payload_len_out)
{
    if (sz < 64 || memcmp(d, "HUG1", 4)) { fprintf(stderr, "hug: not HUG1\n"); return -1; }
    if (rd16(d + 4) != 1) { fprintf(stderr, "hug: bad HUG1 version\n"); return -1; }
    uint32_t mo = rd32(d + 8), ms = rd32(d + 12), po = rd32(d + 16), ps = rd32(d + 20);
    uint32_t so = rd32(d + 24), ss = rd32(d + 28);
    if (mo < 64 || mo > sz || ms > sz - mo || po > sz || ps > sz - po ||
        (ss && (so > sz || ss > sz - so))) {
        fprintf(stderr, "hug: HUG1 segment out of bounds\n"); return -1;
    }
    uint8_t *mj = (uint8_t *)malloc(1024 * 1024);
    if (!mj) return -1;
    uint32_t mlen = 0;
    if (inflate_zlib(d + mo, ms, mj, 1024 * 1024, &mlen) < 0 || !json_looks_valid(mj, mlen)) {
        fprintf(stderr, "hug: HUG1 manifest inflate/json failed\n"); free(mj); return -1;
    }
    uint8_t *pr = (uint8_t *)malloc(16 * 1024 * 1024);
    if (!pr) { free(mj); return -1; }
    uint32_t plen = 0;
    if (inflate_zlib(d + po, ps, pr, 16 * 1024 * 1024, &plen) < 0) {
        fprintf(stderr, "hug: HUG1 payload inflate failed\n"); free(mj); free(pr); return -1;
    }
    if (parse_res_records(pr, plen, NULL, 0, NULL) < 0) {
        fprintf(stderr, "hug: HUG1 payload records malformed\n"); free(mj); free(pr); return -1;
    }
    if (manifest_out) *manifest_out = mj; else free(mj);
    if (manifest_len_out) *manifest_len_out = mlen;
    if (payload_out) *payload_out = pr; else free(pr);
    if (payload_len_out) *payload_len_out = plen;
    if (verbose) fprintf(stderr, "hug: verify HUG1 structural+zlib+json OK\n");
    return 0;
}

static int verify_hug0(const uint8_t *d, size_t sz, int verbose)
{
    if (sz < 64 || memcmp(d, "HUG\0", 4)) { fprintf(stderr, "hug: not HUG0\n"); return -1; }
    uint32_t ver = rd32(d + 4), mo = rd32(d + 8), ms = rd32(d + 12);
    uint32_t co = rd32(d + 16), cs = rd32(d + 20);
    uint32_t doff = rd32(d + 24), dsz = rd32(d + 28);
    if (ver != 1) { fprintf(stderr, "hug: bad HUG0 version %u\n", ver); return -1; }
    if (mo < 64 || mo > sz || ms > sz - mo || co > sz || cs > sz - co ||
        (dsz && (doff > sz || dsz > sz - doff))) {
        fprintf(stderr, "hug: HUG0 segment out of bounds\n"); return -1;
    }
    if (!json_looks_valid(d + mo, ms)) { fprintf(stderr, "hug: HUG0 manifest not JSON object\n"); return -1; }
    if (verbose) fprintf(stderr, "hug: verify HUG0 structural OK (legacy kernel loader format)\n");
    return 0;
}

/* ---------- commands ---------- */
static void info_hug2(const uint8_t *d, size_t sz)
{
    hug2_hdr_t h;
    hug_res_t recs[128];
    int nrecs = 0;
    uint8_t *res_raw = NULL;
    uint32_t res_raw_len = 0;
    if (verify_hug2(d, sz, &h, 0, &res_raw, &res_raw_len, recs, 128, &nrecs) < 0) exit(1);
    char app_id[256] = "?", app_name[256] = "?", version[128] = "?", entry[256] = "?", abi[64] = "?";
    const uint8_t *mf = d + h.manifest_offset;
    json_find_string((const char *)mf, h.manifest_size, "app_id", app_id, sizeof(app_id));
    json_find_string((const char *)mf, h.manifest_size, "app_name", app_name, sizeof(app_name));
    json_find_string((const char *)mf, h.manifest_size, "version", version, sizeof(version));
    json_find_string((const char *)mf, h.manifest_size, "entry", entry, sizeof(entry));
    json_find_string((const char *)mf, h.manifest_size, "abi", abi, sizeof(abi));
    printf("format: HUG2\n");
    printf("app_id: %s\n", app_id);
    printf("app_name: %s\n", app_name);
    printf("version: %s\n", version);
    printf("abi: %s (header abi_version=%u)\n", abi, h.abi_version);
    printf("entry: %s\n", entry);
    printf("manifest: offset=%u size=%u crc32=%08x\n", h.manifest_offset, h.manifest_size, h.manifest_crc32);
    if (h.elf_size) {
        char eabi[32], etype[32];
        uint64_t ent = 0;
        if (elf_inspect(d + h.elf_offset, h.elf_size, eabi, sizeof(eabi), etype, sizeof(etype), &ent) == 0) {
            printf("elf: offset=%u size=%u type=%s entry=0x%llx abi=%s\n",
                   h.elf_offset, h.elf_size, etype, (unsigned long long)ent, eabi);
        } else {
            printf("elf: offset=%u size=%u (invalid)\n", h.elf_offset, h.elf_size);
        }
    } else {
        printf("elf: none\n");
    }
    printf("resources: offset=%u stored=%u raw=%u flags2=%u count=%d\n",
           h.resources_offset, h.resources_size, h.resources_raw_size, h.flags2, nrecs);
    for (int i = 0; i < nrecs; i++)
        printf("  res[%d]: %.*s (%u bytes)\n", i, (int)recs[i].name_len, (const char *)recs[i].name, recs[i].data_len);
    printf("signature: %s\n", h.signature_size ? "present (64 bytes)" : "none (unsigned)");
    if (h.flags2 & 1u) free(res_raw);
}

static void info_hug1(const uint8_t *d, size_t sz)
{
    uint8_t *mf = NULL, *pr = NULL;
    uint32_t mlen = 0, plen = 0;
    if (verify_hug1(d, sz, 0, &mf, &mlen, &pr, &plen) < 0) exit(1);
    char app_id[256] = "?", app_name[256] = "?", version[128] = "?";
    json_find_string((const char *)mf, mlen, "app_id", app_id, sizeof(app_id));
    json_find_string((const char *)mf, mlen, "app_name", app_name, sizeof(app_name));
    json_find_string((const char *)mf, mlen, "version", version, sizeof(version));
    printf("format: HUG1 (legacy release format)\n");
    printf("app_id: %s\n", app_id);
    printf("app_name: %s\n", app_name);
    printf("version: %s\n", version);
    printf("manifest: offset=%u size=%u (zlib, raw=%u)\n", rd32(d + 8), rd32(d + 12), mlen);
    printf("payload: offset=%u size=%u (zlib, raw=%u)\n", rd32(d + 16), rd32(d + 20), plen);
    printf("signature: %s\n", rd32(d + 36) ? "present" : "none (unsigned)");
    free(mf); free(pr);
}

static void info_hug0(const uint8_t *d, size_t sz)
{
    if (verify_hug0(d, sz, 0) < 0) exit(1);
    uint32_t mo = rd32(d + 8), ms = rd32(d + 12);
    char app_id[256] = "?", app_name[256] = "?", version[128] = "?";
    json_find_string((const char *)d + mo, ms, "app_id", app_id, sizeof(app_id));
    json_find_string((const char *)d + mo, ms, "app_name", app_name, sizeof(app_name));
    json_find_string((const char *)d + mo, ms, "version", version, sizeof(version));
    printf("format: HUG0 (legacy kernel loader format)\n");
    printf("app_id: %s\n", app_id);
    printf("app_name: %s\n", app_name);
    printf("version: %s\n", version);
    printf("manifest: offset=%u size=%u\n", mo, ms);
    printf("code: offset=%u size=%u\n", rd32(d + 16), rd32(d + 20));
    printf("entry_point: 0x%x flags: 0x%x\n", rd32(d + 32), rd32(d + 36));
}

static int cmd_info(const char *path)
{
    size_t sz = 0;
    uint8_t *d = load_file(path, &sz);
    if (!d) { fprintf(stderr, "hug: cannot read %s: %s\n", path, strerror(errno)); return 1; }
    if (sz >= 4 && !memcmp(d, "HUG2", 4)) info_hug2(d, sz);
    else if (sz >= 4 && !memcmp(d, "HUG1", 4)) info_hug1(d, sz);
    else if (sz >= 4 && !memcmp(d, "HUG\0", 4)) info_hug0(d, sz);
    else { fprintf(stderr, "hug: unknown magic\n"); free(d); return 1; }
    free(d);
    return 0;
}

static int cmd_verify(const char *path)
{
    size_t sz = 0;
    uint8_t *d = load_file(path, &sz);
    if (!d) { fprintf(stderr, "hug: cannot read %s: %s\n", path, strerror(errno)); return 1; }
    int rc = 1;
    if (sz >= 4 && !memcmp(d, "HUG2", 4)) {
        hug2_hdr_t h;
        if (verify_hug2(d, sz, &h, 0, NULL, NULL, NULL, 0, NULL) == 0) {
            printf("HUG2 VERIFY OK (manifest_crc32=%08x, elf=%u, resources=%u, signature=%s)\n",
                   h.manifest_crc32, h.elf_size, h.resources_size,
                   h.signature_size ? "present" : "unsigned");
            rc = 0;
        }
    } else if (sz >= 4 && !memcmp(d, "HUG1", 4)) {
        if (verify_hug1(d, sz, 0, NULL, NULL, NULL, NULL) == 0) {
            printf("HUG1 VERIFY OK\n"); rc = 0;
        }
    } else if (sz >= 4 && !memcmp(d, "HUG\0", 4)) {
        if (verify_hug0(d, sz, 0) == 0) {
            printf("HUG0 VERIFY OK\n"); rc = 0;
        }
    } else {
        fprintf(stderr, "hug: unknown magic\n");
    }
    free(d);
    return rc;
}

static int write_manifest_to(const char *root, const uint8_t *mf, uint32_t mlen)
{
    char path[512];
    snprintf(path, sizeof(path), "%s/manifest.json", root);
    return write_file_mode(path, mf, mlen, 0644);
}

static int write_records_to(const char *root, hug_res_t *recs, int nrecs)
{
    for (int i = 0; i < nrecs; i++) {
        char name[256], path[768];
        memcpy(name, recs[i].name, recs[i].name_len); name[recs[i].name_len] = 0;
        snprintf(path, sizeof(path), "%s/%s", root, name);
        if (path_parent_mkdir(path) < 0) { fprintf(stderr, "hug: mkdir for %s failed\n", path); return -1; }
        if (write_file_mode(path, recs[i].data, recs[i].data_len, 0644) < 0) {
            fprintf(stderr, "hug: write %s failed: %s\n", path, strerror(errno)); return -1;
        }
    }
    return 0;
}

static int cmd_unpack(const char *path, const char *outdir)
{
    size_t sz = 0;
    uint8_t *d = load_file(path, &sz);
    if (!d) { fprintf(stderr, "hug: cannot read %s: %s\n", path, strerror(errno)); return 1; }
    if (mkdir_p(outdir) < 0) { fprintf(stderr, "hug: cannot create %s\n", outdir); free(d); return 1; }
    if (sz >= 4 && !memcmp(d, "HUG2", 4)) {
        hug2_hdr_t h;
        hug_res_t recs[128];
        int nrecs = 0;
        uint8_t *res_raw = NULL;
        uint32_t res_raw_len = 0;
        if (verify_hug2(d, sz, &h, 0, &res_raw, &res_raw_len, recs, 128, &nrecs) < 0) { free(d); return 1; }
        if (write_manifest_to(outdir, d + h.manifest_offset, h.manifest_size) < 0) goto fail2;
        if (write_records_to(outdir, recs, nrecs) < 0) goto fail2;
        if (h.elf_size) {
            char entry[256], opath[768];
            if (json_find_string((const char *)d + h.manifest_offset, h.manifest_size,
                                 "entry", entry, sizeof(entry)) < 0) goto fail2;
            snprintf(opath, sizeof(opath), "%s/%s", outdir, entry);
            if (path_parent_mkdir(opath) < 0 ||
                write_file_mode(opath, d + h.elf_offset, h.elf_size, 0755) < 0) goto fail2;
        }
        printf("HUG2 UNPACK OK -> %s (resources=%d)\n", outdir, nrecs);
        if (h.flags2 & 1u) free(res_raw);
        free(d);
        return 0;
fail2:
        if (h.flags2 & 1u) free(res_raw);
        free(d);
        return 1;
    } else if (sz >= 4 && !memcmp(d, "HUG1", 4)) {
        uint8_t *mf = NULL, *pr = NULL;
        uint32_t mlen = 0, plen = 0;
        if (verify_hug1(d, sz, 0, &mf, &mlen, &pr, &plen) < 0) { free(d); return 1; }
        hug_res_t recs[256];
        int nrecs = 0;
        if (parse_res_records(pr, plen, recs, 256, &nrecs) < 0) { free(mf); free(pr); free(d); return 1; }
        int rc = write_manifest_to(outdir, mf, mlen);
        if (rc == 0) rc = write_records_to(outdir, recs, nrecs);
        if (rc == 0) printf("HUG1 UNPACK OK -> %s (files=%d)\n", outdir, nrecs);
        free(mf); free(pr); free(d);
        return rc == 0 ? 0 : 1;
    } else if (sz >= 4 && !memcmp(d, "HUG\0", 4)) {
        if (verify_hug0(d, sz, 0) < 0) { free(d); return 1; }
        if (write_manifest_to(outdir, d + rd32(d + 8), rd32(d + 12)) < 0) { free(d); return 1; }
        char opath[768];
        snprintf(opath, sizeof(opath), "%s/code.bin", outdir);
        if (write_file_mode(opath, d + rd32(d + 16), rd32(d + 20), 0755) < 0) { free(d); return 1; }
        printf("HUG0 UNPACK OK -> %s (legacy code.bin)\n", outdir);
        free(d);
        return 0;
    }
    fprintf(stderr, "hug: unknown magic\n");
    free(d);
    return 1;
}

/* ---------- hepkg install/list/info/remove/doctor (I1) ---------- */

static const char *hepkg_data_root(void)
{
    const char *v = getenv("HEPKG_DATA_ROOT");
    return (v && v[0]) ? v : "/data";
}

static const char *hepkg_cfg_root(void)
{
    const char *v = getenv("HEPKG_CFG_ROOT");
    return (v && v[0]) ? v : "/cfg";
}

static void clean_field(char *s)
{
    for (char *p = s; *p; p++) {
        if (*p == '\t' || *p == '\n' || *p == '\r') *p = ' ';
    }
}

static int json_find_uint(const char *json, size_t json_len, const char *key, unsigned long *out)
{
    char pat[128];
    if (strlen(key) + 3 >= sizeof(pat)) return -1;
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    size_t patlen = strlen(pat), i = 0;
    while (i + patlen <= json_len) {
        if (!memcmp(json + i, pat, patlen)) {
            size_t p = i + patlen;
            while (p < json_len && (json[p] == ' ' || json[p] == '\t' || json[p] == '\r' || json[p] == '\n')) p++;
            if (p >= json_len || json[p] != ':') { i++; continue; }
            p++;
            while (p < json_len && (json[p] == ' ' || json[p] == '\t' || json[p] == '\r' || json[p] == '\n')) p++;
            if (p >= json_len || json[p] < '0' || json[p] > '9') { i++; continue; }
            unsigned long v = 0;
            while (p < json_len && json[p] >= '0' && json[p] <= '9') {
                v = v * 10 + (unsigned long)(json[p] - '0');
                p++;
            }
            *out = v;
            return 0;
        }
        i++;
    }
    return -1;
}

static int rm_rf(const char *path)
{
    struct stat st;
    if (lstat(path, &st) < 0) return errno == ENOENT ? 0 : -1;
    if (S_ISDIR(st.st_mode)) {
        DIR *d = opendir(path);
        if (!d) return -1;
        struct dirent *e;
        while ((e = readdir(d))) {
            if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
            char child[1024];
            if (snprintf(child, sizeof(child), "%s/%s", path, e->d_name) >= (int)sizeof(child)) {
                closedir(d); return -1;
            }
            if (rm_rf(child) < 0) { closedir(d); return -1; }
        }
        closedir(d);
        return rmdir(path);
    }
    return unlink(path);
}

static int registry_update(const char *app_id, const char *newline, int remove_entry)
{
    const char *data = hepkg_data_root();
    char reg[768], tmp[768];
    snprintf(reg, sizeof(reg), "%s/apps/registry.tsv", data);
    snprintf(tmp, sizeof(tmp), "%s/apps/.registry.tsv.tmp.%ld", data, (long)getpid());
    FILE *fi = fopen(reg, "r");
    FILE *fo = fopen(tmp, "w");
    if (!fo) { if (fi) fclose(fi); return -1; }
    int wrote_new = 0;
    if (fi) {
        char line[2048];
        while (fgets(line, sizeof(line), fi)) {
            if (!strncmp(line, app_id, strlen(app_id)) && line[strlen(app_id)] == '\t') {
                if (!remove_entry && newline && !wrote_new) { fputs(newline, fo); wrote_new = 1; }
                continue;
            }
            fputs(line, fo);
        }
        fclose(fi);
    }
    if (!remove_entry && newline && !wrote_new) fputs(newline, fo);
    fflush(fo);
    fsync(fileno(fo));
    fclose(fo);
    if (rename(tmp, reg) < 0) { unlink(tmp); return -1; }
    char appsdir[700];
    snprintf(appsdir, sizeof(appsdir), "%s/apps", data);
    sync_dir_path(appsdir);
    return 0;
}

static int cmd_install(const char *path)
{
    const char *data = hepkg_data_root();
    struct stat dst;
    if (stat(data, &dst) < 0 || !S_ISDIR(dst.st_mode)) {
        fprintf(stderr, "hepkg: data partition not found: %s (mount/create /data first)\n", data);
        return 1;
    }
    size_t sz = 0;
    uint8_t *d = load_file(path, &sz);
    if (!d) { fprintf(stderr, "hepkg: cannot read %s: %s\n", path, strerror(errno)); return 1; }
    if (sz < 4 || memcmp(d, "HUG2", 4)) {
        fprintf(stderr, "hepkg: install currently accepts HUG2 packages only\n");
        free(d); return 1;
    }
    hug2_hdr_t h;
    hug_res_t recs[128];
    int nrecs = 0;
    uint8_t *res_raw = NULL;
    uint32_t res_raw_len = 0;
    if (verify_hug2(d, sz, &h, 0, &res_raw, &res_raw_len, recs, 128, &nrecs) < 0) { free(d); return 1; }
    const uint8_t *mf = d + h.manifest_offset;
    char app_id[256], entry[256] = "", name[256], category[64] = "app", runtime[64] = "native64";
    char session[64] = "none", icon[256] = "";
    unsigned long min_mem = 0;
    if (json_find_string((const char *)mf, h.manifest_size, "app_id", app_id, sizeof(app_id)) < 0 ||
        !safe_app_id(app_id)) {
        fprintf(stderr, "hepkg: invalid app_id\n"); goto fail;
    }
    if (h.elf_size && (json_find_string((const char *)mf, h.manifest_size, "entry", entry, sizeof(entry)) < 0 ||
                       !safe_relpath(entry))) {
        fprintf(stderr, "hepkg: invalid entry\n"); goto fail;
    }
    if (json_find_string((const char *)mf, h.manifest_size, "name_zh", name, sizeof(name)) < 0 &&
        json_find_string((const char *)mf, h.manifest_size, "name", name, sizeof(name)) < 0 &&
        json_find_string((const char *)mf, h.manifest_size, "app_name", name, sizeof(name)) < 0) {
        snprintf(name, sizeof(name), "%s", app_id);
    }
    json_find_string((const char *)mf, h.manifest_size, "category", category, sizeof(category));
    json_find_string((const char *)mf, h.manifest_size, "runtime", runtime, sizeof(runtime));
    json_find_string((const char *)mf, h.manifest_size, "session", session, sizeof(session));
    json_find_string((const char *)mf, h.manifest_size, "icon", icon, sizeof(icon));
    json_find_uint((const char *)mf, h.manifest_size, "min_memory_mb", &min_mem);

    char apps[512], staging_base[768], staging[1024], final[768], old[768];
    snprintf(apps, sizeof(apps), "%s/apps", data);
    snprintf(staging_base, sizeof(staging_base), "%s/apps/.staging", data);
    if (mkdir_p(apps) < 0) { fprintf(stderr, "hepkg: cannot create %s: %s\n", apps, strerror(errno)); goto fail; }
    if (mkdir_p(staging_base) < 0) { fprintf(stderr, "hepkg: cannot create %s: %s\n", staging_base, strerror(errno)); goto fail; }
    snprintf(staging, sizeof(staging), "%s/%s.%ld", staging_base, app_id, (long)getpid());
    snprintf(final, sizeof(final), "%s/%s", apps, app_id);
    snprintf(old, sizeof(old), "%s/.old.%s.%ld", apps, app_id, (long)getpid());
    rm_rf(staging);
    if (mkdir_p(staging) < 0) { fprintf(stderr, "hepkg: cannot create staging: %s\n", strerror(errno)); goto fail; }

    if (write_manifest_to(staging, mf, h.manifest_size) < 0) { fprintf(stderr, "hepkg: write manifest failed\n"); goto fail_stage; }
    if (write_records_to(staging, recs, nrecs) < 0) { fprintf(stderr, "hepkg: write resources failed\n"); goto fail_stage; }
    char staged_entry[1024] = "", final_entry[1024] = "";
    if (h.elf_size) {
        snprintf(staged_entry, sizeof(staged_entry), "%s/%s", staging, entry);
        if (path_parent_mkdir(staged_entry) < 0 ||
            write_file_mode(staged_entry, d + h.elf_offset, h.elf_size, 0755) < 0) {
            fprintf(stderr, "hepkg: write ELF %s failed: %s\n", staged_entry, strerror(errno)); goto fail_stage;
        }
    }
    sync_dir_path(staging);

    /* Atomic swap: old -> .old, staging -> final; rollback on failure. */
    rm_rf(old);
    int had_old = (rename(final, old) == 0);
    if (rename(staging, final) < 0) {
        int e = errno;
        if (had_old) rename(old, final);
        rm_rf(staging);
        fprintf(stderr, "hepkg: atomic swap failed: %s\n", strerror(e));
        goto fail;
    }
    sync_dir_path(apps);
    if (had_old) { rm_rf(old); sync_dir_path(apps); }

    if (entry[0]) snprintf(final_entry, sizeof(final_entry), "%s/%s", final, entry);
    clean_field(name); clean_field(category); clean_field(runtime); clean_field(session);
    char icon_abs[1024] = "";
    if (icon[0] && safe_relpath(icon)) snprintf(icon_abs, sizeof(icon_abs), "%s/%s", final, icon);
    char line[2048];
    snprintf(line, sizeof(line), "%s\t%s\t%s\t%s\t%s\t%s\t%s\t%lu\n",
             app_id, name, category, runtime, session, final_entry, icon_abs, min_mem);
    if (registry_update(app_id, line, 0) < 0) {
        fprintf(stderr, "hepkg: installed files but registry update failed\n");
        /* Keep files; doctor will show orphan. */
    }
    printf("HUG2 INSTALL OK app_id=%s\n", app_id);
    printf("  root: %s\n", final);
    printf("  manifest: %s/manifest.json\n", final);
    if (final_entry[0]) printf("  entry: %s\n", final_entry);
    printf("  resources: %d\n", nrecs);
    printf("  registry: %s/apps/registry.tsv\n", data);
    if (h.flags2 & 1u) free(res_raw);
    free(d);
    return 0;
fail_stage:
    rm_rf(staging);
fail:
    if (h.flags2 & 1u) free(res_raw);
    free(d);
    return 1;
}

static int cmd_list(void)
{
    const char *data = hepkg_data_root();
    char reg[768];
    snprintf(reg, sizeof(reg), "%s/apps/registry.tsv", data);
    FILE *f = fopen(reg, "r");
    if (!f) { printf("(no packages installed)\n"); return 0; }
    char line[2048];
    int n = 0;
    while (fgets(line, sizeof(line), f)) {
        if (line[0] == '\n' || line[0] == 0) continue;
        if (n == 0) printf("APP_ID\tNAME\tCATEGORY\tRUNTIME\tSESSION\tENTRY\tMIN_MEM_MB\n");
        char *cols[8] = {0};
        char *p = line;
        for (int i = 0; i < 8; i++) {
            cols[i] = p;
            char *tab = strchr(p, '\t');
            if (tab) { *tab = 0; p = tab + 1; } else { p = p + strlen(p); if (i < 7) cols[i + 1] = p; }
        }
        char *nl = strchr(cols[7] ? cols[7] : "", '\n'); if (nl) *nl = 0;
        nl = strchr(cols[6] ? cols[6] : "", '\n'); if (nl) *nl = 0;
        printf("%s\t%s\t%s\t%s\t%s\t%s\t%s\n",
               cols[0], cols[1] ? cols[1] : "", cols[2] ? cols[2] : "",
               cols[3] ? cols[3] : "", cols[4] ? cols[4] : "",
               cols[5] ? cols[5] : "", cols[7] ? cols[7] : "");
        n++;
    }
    fclose(f);
    if (n == 0) printf("(no packages installed)\n");
    return 0;
}

static int cmd_info_app(const char *app_id)
{
    if (!safe_app_id(app_id)) { fprintf(stderr, "hepkg: invalid app_id\n"); return 1; }
    char p[1024];
    snprintf(p, sizeof(p), "%s/apps/%s/manifest.json", hepkg_data_root(), app_id);
    size_t sz = 0;
    uint8_t *d = load_file(p, &sz);
    if (!d) { fprintf(stderr, "hepkg: package not installed: %s\n", app_id); return 1; }
    printf("Package: %s\n", app_id);
    fwrite(d, 1, sz, stdout);
    if (sz == 0 || d[sz - 1] != '\n') printf("\n");
    free(d);
    return 0;
}

static int cmd_remove_app(const char *app_id, int purge)
{
    if (!safe_app_id(app_id)) { fprintf(stderr, "hepkg: invalid app_id\n"); return 1; }
    const char *data = hepkg_data_root();
    char final[768], cfg[768];
    snprintf(final, sizeof(final), "%s/apps/%s", data, app_id);
    snprintf(cfg, sizeof(cfg), "%s/%s", hepkg_cfg_root(), app_id);
    struct stat st;
    int existed = (lstat(final, &st) == 0);
    if (existed && rm_rf(final) < 0) {
        fprintf(stderr, "hepkg: remove %s failed: %s\n", final, strerror(errno));
        return 1;
    }
    if (registry_update(app_id, NULL, 1) < 0) {
        fprintf(stderr, "hepkg: registry update failed\n");
        return 1;
    }
    if (purge) rm_rf(cfg);
    printf("REMOVED app_id=%s purge=%d keep_cfg=%s\n", app_id, purge, purge ? "no" : "yes");
    return existed ? 0 : 1;
}

static int cmd_doctor(void)
{
    const char *data = hepkg_data_root();
    char apps[768], reg[768], stg[768];
    snprintf(apps, sizeof(apps), "%s/apps", data);
    snprintf(reg, sizeof(reg), "%s/apps/registry.tsv", data);
    snprintf(stg, sizeof(stg), "%s/apps/.staging", data);
    struct stat st;
    int ok = 1;
    if (stat(data, &st) < 0 || !S_ISDIR(st.st_mode)) {
        printf("[FAIL] data_root %s: not found\n", data); ok = 0;
    } else if (access(data, W_OK) < 0) {
        printf("[FAIL] data_root %s: not writable\n", data); ok = 0;
    } else printf("[OK] data_root %s writable\n", data);
    if (stat(apps, &st) == 0 && S_ISDIR(st.st_mode)) printf("[OK] apps_dir %s\n", apps);
    else printf("[WARN] apps_dir %s missing (no packages yet)\n", apps);
    FILE *f = stat(reg, &st) == 0 ? fopen(reg, "r") : NULL;
    printf("[%s] registry %s\n", f ? "OK" : "WARN", reg);
    int entries = 0, missing = 0;
    if (f) {
        char line[2048];
        while (fgets(line, sizeof(line), f)) {
            char *tab = strchr(line, '\t');
            if (!tab) continue;
            *tab = 0;
            entries++;
            /* entry column is field 6; simple parse */
            char *p = tab + 1; int fld = 1; char *entry = NULL;
            while (p && *p) {
                char *t = strchr(p, '\t');
                if (t) *t = 0;
                fld++;
                if (fld == 6) { entry = p; break; }
                p = t ? t + 1 : NULL;
            }
            (void)entry;
            char dir[1024];
            snprintf(dir, sizeof(dir), "%s/%s", apps, line);
            if (stat(dir, &st) < 0 || !S_ISDIR(st.st_mode)) {
                printf("[WARN] registry entry missing dir: %s\n", line); missing++;
            }
        }
        fclose(f);
    }
    int leftover = 0;
    DIR *d = opendir(stg);
    if (d) {
        struct dirent *e;
        while ((e = readdir(d))) if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..")) leftover++;
        closedir(d);
    }
    printf("[%s] staging leftovers: %d\n", leftover ? "WARN" : "OK", leftover);
    printf("SUMMARY entries=%d missing=%d staging=%d %s\n", entries, missing, leftover, ok ? "OK" : "FAIL");
    return ok ? 0 : 1;
}

/* ---------- pack HUG2 ---------- */
typedef struct {
    char *data;
    size_t len, cap;
} buf_t;

static int buf_reserve(buf_t *b, size_t extra)
{
    if (b->len + extra <= b->cap) return 0;
    size_t nc = b->cap ? b->cap : 4096;
    while (nc < b->len + extra) nc *= 2;
    char *nd = (char *)realloc(b->data, nc);
    if (!nd) return -1;
    b->data = nd; b->cap = nc;
    return 0;
}
static int buf_add(buf_t *b, const void *p, size_t n)
{
    if (buf_reserve(b, n) < 0) return -1;
    memcpy(b->data + b->len, p, n);
    b->len += n;
    return 0;
}
static int buf_add16(buf_t *b, uint16_t v) { uint8_t t[2]; wr16(t, v); return buf_add(b, t, 2); }
static int buf_add32(buf_t *b, uint32_t v) { uint8_t t[4]; wr32(t, v); return buf_add(b, t, 4); }

static int add_resource_file(buf_t *rb, int *nres, const char *full, const char *rel)
{
    size_t flen = 0;
    uint8_t *fd = load_file(full, &flen);
    if (!fd) { fprintf(stderr, "hug: cannot read resource %s: %s\n", full, strerror(errno)); return -1; }
    if (!safe_relpath(rel) || strlen(rel) >= 256 || flen > 0xFFFFFFFFu) {
        fprintf(stderr, "hug: invalid resource path/size %s\n", rel); free(fd); return -1;
    }
    int rc = buf_add16(rb, (uint16_t)strlen(rel));
    if (rc == 0) rc = buf_add(rb, rel, strlen(rel));
    if (rc == 0) rc = buf_add32(rb, (uint32_t)flen);
    if (rc == 0) rc = buf_add(rb, fd, flen);
    free(fd);
    if (rc == 0) (*nres)++;
    return rc;
}

static int parse_manifest_resources(buf_t *rb, int *nres, const char *dir,
                                    const uint8_t *mf, size_t mlen)
{
    const char *pat = "\"resources\"";
    size_t patlen = strlen(pat);
    size_t i = 0;
    while (i + patlen <= mlen && memcmp(mf + i, pat, patlen)) i++;
    if (i + patlen > mlen) return 0; /* optional field */
    size_t p = i + patlen;
    while (p < mlen && (mf[p] == ' ' || mf[p] == '\t' || mf[p] == '\r' || mf[p] == '\n')) p++;
    if (p >= mlen || mf[p] != ':') return -1;
    p++;
    while (p < mlen && (mf[p] == ' ' || mf[p] == '\t' || mf[p] == '\r' || mf[p] == '\n')) p++;
    if (p >= mlen || mf[p] != '[') return -1;
    p++;
    for (;;) {
        while (p < mlen && (mf[p] == ' ' || mf[p] == '\t' || mf[p] == '\r' || mf[p] == '\n')) p++;
        if (p >= mlen) return -1;
        if (mf[p] == ']') return 0;
        if (mf[p] != '"') return -1;
        p++;
        char rel[256];
        size_t o = 0;
        while (p < mlen && mf[p] != '"') {
            char c = (char)mf[p++];
            if (c == '\\' && p < mlen) {
                char e = (char)mf[p++];
                if (e == 'n') c = '\n'; else if (e == 't') c = '\t'; else if (e == 'r') c = '\r'; else c = e;
            }
            if (o + 1 >= sizeof(rel)) return -1;
            rel[o++] = c;
        }
        if (p >= mlen || mf[p] != '"') return -1;
        p++;
        rel[o] = 0;
        if (!safe_relpath(rel)) { fprintf(stderr, "hug: invalid resource path %s\n", rel); return -1; }
        char full[768];
        snprintf(full, sizeof(full), "%s/%s", dir, rel);
        if (add_resource_file(rb, nres, full, rel) < 0) return -1;
        while (p < mlen && (mf[p] == ' ' || mf[p] == '\t' || mf[p] == '\r' || mf[p] == '\n')) p++;
        if (p >= mlen) return -1;
        if (mf[p] == ',') { p++; continue; }
        if (mf[p] == ']') return 0;
        return -1;
    }
}

static int cmd_pack(const char *dir, const char *outpath)
{
    char mpath[768];
    snprintf(mpath, sizeof(mpath), "%s/manifest.json", dir);
    size_t mlen = 0;
    uint8_t *mf = load_file(mpath, &mlen);
    if (!mf) { fprintf(stderr, "hug: cannot read %s: %s\n", mpath, strerror(errno)); return 1; }
    if (!json_looks_valid(mf, (uint32_t)mlen) || mlen > 0xFFFFFFFFu) {
        fprintf(stderr, "hug: manifest.json is not a JSON object\n"); free(mf); return 1;
    }
    char app_id[256], entry[256] = "";
    if (json_find_string((const char *)mf, mlen, "app_id", app_id, sizeof(app_id)) < 0 || !safe_app_id(app_id)) {
        fprintf(stderr, "hug: manifest missing/invalid app_id\n"); free(mf); return 1;
    }
    uint8_t *elf = NULL;
    size_t elen = 0;
    if (json_find_string((const char *)mf, mlen, "entry", entry, sizeof(entry)) == 0 && entry[0]) {
        if (!safe_relpath(entry)) { fprintf(stderr, "hug: manifest invalid entry path\n"); free(mf); return 1; }
        char epath[768];
        snprintf(epath, sizeof(epath), "%s/%s", dir, entry);
        elf = load_file(epath, &elen);
        if (!elf) { fprintf(stderr, "hug: cannot read ELF entry %s: %s\n", epath, strerror(errno)); free(mf); return 1; }
        if (elf_inspect(elf, elen, NULL, 0, NULL, 0, NULL) < 0) {
            fprintf(stderr, "hug: entry %s is not a valid ELF64 x86_64/aarch64\n", entry); free(elf); free(mf); return 1;
        }
    }
    buf_t rb;
    memset(&rb, 0, sizeof(rb));
    int nres = 0;
    if (parse_manifest_resources(&rb, &nres, dir, mf, mlen) < 0) {
        fprintf(stderr, "hug: failed reading manifest resources list\n");
        free(rb.data); free(elf); free(mf); return 1;
    }
    uint32_t manifest_size = (uint32_t)mlen;
    uint32_t elf_size = (uint32_t)elen;
    uint32_t resources_size = (uint32_t)rb.len;
    uint32_t manifest_offset = 64;
    uint32_t elf_offset = (manifest_offset + manifest_size + 7u) & ~7u;
    uint32_t resources_offset = 0;
    if (elf_size) resources_offset = (elf_offset + elf_size + 7u) & ~7u;
    else resources_offset = (manifest_offset + manifest_size + 7u) & ~7u;
    if (!resources_size) resources_offset = 0;
    uint32_t total = 64 + manifest_size;
    if (elf_size) total = elf_offset + elf_size;
    if (resources_size) total = resources_offset + resources_size;
    uint8_t *out = (uint8_t *)malloc(total);
    if (!out) { free(rb.data); free(elf); free(mf); return 1; }
    memset(out, 0, total);
    memcpy(out, "HUG2", 4);
    wr16(out + 4, 2);
    uint16_t flags = elf_size ? (1u << 2) : 0;
    wr16(out + 6, flags);
    wr32(out + 8, manifest_offset);
    wr32(out + 12, manifest_size);
    wr32(out + 16, elf_size ? elf_offset : 0);
    wr32(out + 20, elf_size);
    wr32(out + 24, resources_size ? resources_offset : 0);
    wr32(out + 28, resources_size);
    wr32(out + 32, 0);
    wr32(out + 36, 0);
    wr32(out + 40, 64);
    wr32(out + 44, 1);
    wr32(out + 48, 0);
    wr32(out + 52, resources_size);
    wr32(out + 56, crc32_ieee(mf, mlen));
    wr32(out + 60, 0);
    memcpy(out + manifest_offset, mf, manifest_size);
    if (elf_size) memcpy(out + elf_offset, elf, elf_size);
    if (resources_size) memcpy(out + resources_offset, rb.data, resources_size);
    if (path_parent_mkdir(outpath) < 0 || write_file_mode(outpath, out, total, 0644) < 0) {
        fprintf(stderr, "hug: cannot write %s: %s\n", outpath, strerror(errno));
        free(out); free(rb.data); free(elf); free(mf); return 1;
    }
    printf("HUG2 PACK OK file=%s total=%u manifest=%u elf=%u resources=%u count=%d crc32=%08x\n",
           outpath, total, manifest_size, elf_size, resources_size, nres, crc32_ieee(mf, mlen));
    free(out); free(rb.data); free(elf); free(mf);
    return 0;
}

#include "hug3_impl.inc"

int main(int argc, char **argv)
{
    if (argc < 2) {
        printf("hug/hepkg %s - HepuOS package tool\n", HUG_VERSION_STR);
        printf("usage:\n");
        printf("  hepkg install <file.hug>        install HUG3 or HUG2 package to /data/apps/<app_id>\n");
        printf("  hepkg list                      list installed packages\n");
        printf("  hepkg info <app_id>             show installed manifest\n");
        printf("  hepkg remove <app_id> [--purge] remove app (keep /cfg/<app_id> unless --purge)\n");
        printf("  hepkg doctor                    check /data, registry, staging\n");
        printf("  hug pack <dir> <out.hug>        pack HUG3 (manifest_version=1) or HUG2 native app\n");
        printf("  hug unpack <file.hug> <dir>     unpack HUG3/HUG2/HUG1/HUG0\n");
        printf("  hug info/verify <file.hug>      inspect/verify package\n");
        printf("  hug info --json <file.hug>      HUG3 metadata JSON (incl. sha256/size)\n");
        printf("  hepkg --version\n");
        return 1;
    }
    if (!strcmp(argv[1], "--version") || !strcmp(argv[1], "-v")) {
        printf("hug %s\n", HUG_VERSION_STR);
        return 0;
    }
    if (!strcmp(argv[1], "info")) {
        if (argc >= 3 && !strcmp(argv[2], "--json")) {
            if (argc < 4) { fprintf(stderr, "hug: info --json needs <file.hug>\n"); return 1; }
            if (!file_is_hug3(argv[3])) {
                fprintf(stderr, "hug: info --json currently supports HUG3 packages only\n");
                return 1;
            }
            return cmd_info_hug3_json(argv[3]);
        }
        if (argc < 3) { fprintf(stderr, "hepkg: info needs <app_id|file.hug|--json <file.hug>>\n"); return 1; }
        const char *a = argv[2];
        size_t al = strlen(a);
        if (al > 4 && !strcmp(a + al - 4, ".hug")) {
            if (file_is_hug3(a)) return cmd_info_hug3(a);
            return cmd_info(a);
        }
        return cmd_info_app(a);
    }
    if (!strcmp(argv[1], "verify")) {
        if (argc < 3) { fprintf(stderr, "hug: verify needs <file.hug>\n"); return 1; }
        if (file_is_hug3(argv[2])) return cmd_verify_hug3(argv[2]);
        return cmd_verify(argv[2]);
    }
    if (!strcmp(argv[1], "unpack")) {
        if (argc < 4) { fprintf(stderr, "hug: unpack needs <file.hug> <dir>\n"); return 1; }
        if (file_is_hug3(argv[2])) return cmd_unpack_hug3(argv[2], argv[3]);
        return cmd_unpack(argv[2], argv[3]);
    }
    if (!strcmp(argv[1], "install")) {
        if (argc < 3) { fprintf(stderr, "hepkg: install needs <file.hug>\n"); return 1; }
        if (file_is_hug3(argv[2])) return cmd_install_hug3(argv[2]);
        return cmd_install(argv[2]);
    }
    if (!strcmp(argv[1], "list")) {
        return cmd_list();
    }
    if (!strcmp(argv[1], "remove") || !strcmp(argv[1], "uninstall")) {
        if (argc < 3) { fprintf(stderr, "hepkg: remove needs <app_id> [--purge]\n"); return 1; }
        int purge = (argc >= 4 && !strcmp(argv[3], "--purge"));
        return cmd_remove_app(argv[2], purge);
    }
    if (!strcmp(argv[1], "doctor")) {
        return cmd_doctor();
    }
    if (!strcmp(argv[1], "pack")) {
        if (argc < 4) { fprintf(stderr, "hug: pack needs <dir> <out.hug>\n"); return 1; }
        return cmd_pack_auto(argv[2], argv[3]);
    }
    fprintf(stderr, "hug: unknown command '%s'\n", argv[1]);
    return 1;
}