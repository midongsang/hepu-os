/* HUG3 (multi-file chunked package) implementation.
 * Included by hug.c after shared helpers; not a standalone translation unit. */
#include <sys/statvfs.h>

#define H3_HEADER_SIZE 96u
#define H3_MANIFEST_MAX (1u * 1024u * 1024u)
#define H3_INDEX_MAX (64u * 1024u * 1024u)
#define H3_PATH_MAX 4096u
#define H3_PATH_BLOB_MAX (16u * 1024u * 1024u)
#define H3_BLOCK_MAX (4u * 1024u * 1024u)
#define H3_CHUNK (1u * 1024u * 1024u)
#define H3_FILES_MAX 65535u
#define H3_BLOCKS_MAX 1000000u
#define H3_SIG_REC 80u
#define H3_SIG_MAX (8u * H3_SIG_REC)

typedef struct {
    char app_id[256];
    char app_name[160];
    char version[80];
    char entry[4104];
    char runtime[32];
    char session[32];
    char icon[4104];
    char arch[64];
    unsigned long version_code;
    unsigned long min_memory_mb;
    int has_icon;
    char requires[1024];   /* comma-separated runtime-* tokens, empty = none */
} h3_manifest_t;

typedef struct {
    int fd;
    uint64_t file_size;
    uint16_t flags;
    uint64_t manifest_offset;
    uint32_t manifest_size;
    uint32_t manifest_crc32;
    uint64_t index_offset;
    uint64_t index_size;
    uint64_t data_offset;
    uint64_t data_size;
    uint64_t signature_offset;
    uint32_t signature_size;
    uint8_t *manifest;
    uint8_t *index;
    uint32_t file_count;
    uint32_t block_count;
    uint32_t path_blob_size;
    uint64_t files_off;
    uint64_t blocks_off;
    uint64_t paths_off;
    h3_manifest_t mf;
} h3_meta_t;

typedef struct {
    char *rel;
    char *full;
    uint64_t size;
    uint32_t mode;
    uint32_t crc;
    uint32_t first_block;
    uint32_t block_count;
} h3_src_t;

static uint64_t h3_align8(uint64_t v) { return (v + 7u) & ~7ULL; }
static uint64_t h3_pad8(uint64_t v) { return (8u - (v & 7u)) & 7u; }

static void wr64(uint8_t *p, uint64_t v)
{
    wr32(p, (uint32_t)v);
    wr32(p + 4, (uint32_t)(v >> 32));
}

static int pread_exact(int fd, uint64_t off, void *buf, size_t len)
{
    uint8_t *p = (uint8_t *)buf;
    size_t done = 0;
    while (done < len) {
        ssize_t r = pread(fd, p + done, len - done, (off_t)(off + done));
        if (r < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (r == 0) { errno = EIO; return -1; }
        done += (size_t)r;
    }
    return 0;
}

static uint32_t crc32_update(uint32_t crc, const uint8_t *data, size_t len)
{
    crc = ~crc;
    for (size_t i = 0; i < len; i++) {
        crc ^= data[i];
        for (int b = 0; b < 8; b++)
            crc = (crc >> 1) ^ (0xEDB88320u & (uint32_t)-(int32_t)(crc & 1u));
    }
    return ~crc;
}

static int h3_path_ok(const uint8_t *p, size_t n)
{
    if (!p || n == 0 || n > H3_PATH_MAX) return 0;
    if (p[0] == '/' || p[n - 1] == '/') return 0;
    size_t seg = 0;
    for (size_t i = 0; i < n; i++) {
        uint8_t c = p[i];
        if (c == 0 || c == '\\') return 0;
        if (c == '/') {
            if (seg == 0 || seg > 255) return 0;
            if (seg == 1 && p[i - 1] == '.') return 0;
            if (seg == 2 && p[i - 2] == '.' && p[i - 1] == '.') return 0;
            seg = 0;
        } else {
            seg++;
            if (seg > 255) return 0;
        }
    }
    if (seg == 0 || seg > 255) return 0;
    if (seg == 1 && p[n - 1] == '.') return 0;
    if (seg == 2 && p[n - 2] == '.' && p[n - 1] == '.') return 0;
    return 1;
}

static int h3_app_id_ok(const char *s)
{
    if (!s || !s[0] || strlen(s) > 128 || !safe_app_id(s)) return 0;
    char c = s[0];
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
}

/* Locate `"key" : [` and return index just after '['; 0 if key absent,
 * -1 if present but malformed. */
static int h3_json_array_begin(const char *j, size_t n, const char *key,
                               size_t *out_pos)
{
    char pat[96];
    if (strlen(key) + 3 >= sizeof(pat)) return -1;
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    size_t kl = strlen(pat), i = 0;
    while (i + kl <= n) {
        if (!memcmp(j + i, pat, kl)) {
            size_t p = i + kl;
            while (p < n && (j[p] == ' ' || j[p] == '\t' || j[p] == '\r' || j[p] == '\n')) p++;
            if (p >= n || j[p] != ':') { i++; continue; }
            p++;
            while (p < n && (j[p] == ' ' || j[p] == '\t' || j[p] == '\r' || j[p] == '\n')) p++;
            if (p >= n || j[p] != '[') return -1;
            *out_pos = p + 1;
            return 1;
        }
        i++;
    }
    return 0;
}

/* Optional `requires`: array of 1..16 runtime token strings (<=63 chars,
 * charset [A-Za-z0-9._+-]); joined with commas into out. Absent = empty. */
static int h3_parse_requires_array(const char *j, size_t n, char *out, size_t cap)
{
    if (!out || cap == 0) return -1;
    out[0] = 0;
    size_t p = 0;
    int found = h3_json_array_begin(j, n, "requires", &p);
    if (found == 0) return 0;
    if (found < 0) return -1;
    int count = 0;
    size_t o = 0;
    for (;;) {
        while (p < n && (j[p] == ' ' || j[p] == '\t' || j[p] == '\r' || j[p] == '\n')) p++;
        if (p >= n) return -1;
        if (j[p] == ']') {
            p++;
            if (count == 0) return -1;
            while (p < n && (j[p] == ' ' || j[p] == '\t' || j[p] == '\r' || j[p] == '\n')) p++;
            if (p < n && j[p] != ',' && j[p] != '}') return -1;
            out[o] = 0;
            return 0;
        }
        if (j[p] != '"') return -1;
        p++;
        size_t t0 = p;
        while (p < n && j[p] != '"') {
            if (j[p] == '\\' || j[p] == 0) return -1;
            p++;
        }
        if (p >= n || p == t0) return -1;
        size_t tl = p - t0;
        if (tl > 63 || count >= 16) return -1;
        for (size_t k = 0; k < tl; k++) {
            char c = j[t0 + k];
            int ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                     (c >= '0' && c <= '9') || c == '-' || c == '_' ||
                     c == '.' || c == '+';
            if (!ok) return -1;
        }
        if (o + tl + 2 >= cap) return -1;
        if (count) out[o++] = ',';
        memcpy(out + o, j + t0, tl);
        o += tl;
        count++;
        p++;
        while (p < n && (j[p] == ' ' || j[p] == '\t' || j[p] == '\r' || j[p] == '\n')) p++;
        if (p >= n) return -1;
        if (j[p] == ',') { p++; continue; }
        if (j[p] == ']') {
            p++;
            while (p < n && (j[p] == ' ' || j[p] == '\t' || j[p] == '\r' || j[p] == '\n')) p++;
            if (p < n && j[p] != ',' && j[p] != '}') return -1;
            out[o] = 0;
            return 0;
        }
        return -1;
    }
}

/* Parse a simple JSON array of strings and validate target_arch values. */
static int h3_parse_arch_array(const char *j, size_t n, char *out, size_t cap)
{
    const char *key = "\"target_arch\"";
    size_t kl = strlen(key), i = 0;
    while (i + kl <= n) {
        if (!memcmp(j + i, key, kl)) {
            size_t p = i + kl;
            while (p < n && (j[p] == ' ' || j[p] == '\t' || j[p] == '\r' || j[p] == '\n')) p++;
            if (p >= n || j[p] != ':') { i++; continue; }
            p++;
            while (p < n && (j[p] == ' ' || j[p] == '\t' || j[p] == '\r' || j[p] == '\n')) p++;
            if (p >= n || j[p] != '[') return -1;
            p++;
            int count = 0, seen[3] = {0, 0, 0};
            size_t o = 0;
            if (out && cap) out[0] = 0;
            for (;;) {
                while (p < n && (j[p] == ' ' || j[p] == '\t' || j[p] == '\r' || j[p] == '\n')) p++;
                if (p >= n) return -1;
                if (j[p] == ']') {
                    p++;
                    if (count == 0) return -1;
                    /* Require nothing but whitespace/end after the array at top level. */
                    while (p < n && (j[p] == ' ' || j[p] == '\t' || j[p] == '\r' || j[p] == '\n')) p++;
                    if (p < n && j[p] != ',' && j[p] != '}') return -1;
                    return 0;
                }
                if (j[p] != '"') return -1;
                p++;
                size_t s0 = p;
                while (p < n && j[p] != '"') {
                    if (j[p] == '\\' || j[p] == 0) return -1;
                    p++;
                }
                if (p >= n) return -1;
                size_t sl = p - s0;
                p++;
                int id = -1;
                if (sl == 6 && !memcmp(j + s0, "x86_64", 6)) id = 0;
                else if (sl == 5 && !memcmp(j + s0, "arm64", 5)) id = 1;
                else if (sl == 4 && !memcmp(j + s0, "i386", 4)) id = 2;
                else return -1;
                if (seen[id]) return -1;
                seen[id] = 1;
                count++;
                if (out && o + sl + 2 < cap) {
                    if (o) out[o++] = ',';
                    memcpy(out + o, j + s0, sl);
                    o += sl;
                    out[o] = 0;
                }
                while (p < n && (j[p] == ' ' || j[p] == '\t' || j[p] == '\r' || j[p] == '\n')) p++;
                if (p >= n) return -1;
                if (j[p] == ',') { p++; continue; }
                if (j[p] == ']') {
                    p++;
                    while (p < n && (j[p] == ' ' || j[p] == '\t' || j[p] == '\r' || j[p] == '\n')) p++;
                    if (p < n && j[p] != ',' && j[p] != '}') return -1;
                    return 0;
                }
                return -1;
            }
        }
        i++;
    }
    return -1;
}

static int h3_manifest_validate(const uint8_t *mf, size_t mlen, h3_manifest_t *out)
{
    if (!mf || mlen == 0 || mlen > H3_MANIFEST_MAX) return -1;
    if (mlen >= 3 && mf[0] == 0xEF && mf[1] == 0xBB && mf[2] == 0xBF) {
        fprintf(stderr, "hug3: manifest must not have UTF-8 BOM\n");
        return -1;
    }
    if (!json_looks_valid(mf, (uint32_t)mlen)) {
        fprintf(stderr, "hug3: manifest is not a JSON object\n");
        return -1;
    }
    const char *j = (const char *)mf;
    h3_manifest_t m;
    memset(&m, 0, sizeof(m));
    unsigned long mv = 0, vc = 0, mm = 0;
    if (json_find_uint(j, mlen, "manifest_version", &mv) < 0 || mv != 1) {
        fprintf(stderr, "hug3: manifest missing/invalid manifest_version (want 1)\n");
        return -1;
    }
    if (json_find_string(j, mlen, "app_id", m.app_id, sizeof(m.app_id)) < 0 || !h3_app_id_ok(m.app_id)) {
        fprintf(stderr, "hug3: manifest missing/invalid app_id\n");
        return -1;
    }
    if (json_find_string(j, mlen, "app_name", m.app_name, sizeof(m.app_name)) < 0) {
        if (json_find_string(j, mlen, "name_zh", m.app_name, sizeof(m.app_name)) < 0) {
            fprintf(stderr, "hug3: manifest missing app_name\n");
            return -1;
        }
    }
    size_t anl = strlen(m.app_name);
    if (anl == 0 || anl > 128) {
        fprintf(stderr, "hug3: manifest app_name length invalid\n");
        return -1;
    }
    if (json_find_string(j, mlen, "version", m.version, sizeof(m.version)) < 0 ||
        m.version[0] == 0 || strlen(m.version) > 64) {
        fprintf(stderr, "hug3: manifest missing/invalid version\n");
        return -1;
    }
    if (json_find_uint(j, mlen, "version_code", &vc) < 0 || vc == 0 || vc > 4294967295UL) {
        fprintf(stderr, "hug3: manifest missing/invalid version_code\n");
        return -1;
    }
    if (h3_parse_arch_array(j, mlen, m.arch, sizeof(m.arch)) < 0) {
        fprintf(stderr, "hug3: manifest missing/invalid target_arch\n");
        return -1;
    }
    if (json_find_string(j, mlen, "runtime", m.runtime, sizeof(m.runtime)) < 0 ||
        (strcmp(m.runtime, "native64") && strcmp(m.runtime, "linux64") &&
         strcmp(m.runtime, "linux32") && strcmp(m.runtime, "session-x11"))) {
        fprintf(stderr, "hug3: manifest missing/unsupported runtime\n");
        return -1;
    }
    if (json_find_string(j, mlen, "session", m.session, sizeof(m.session)) < 0 ||
        (strcmp(m.session, "none") && strcmp(m.session, "display") &&
         strcmp(m.session, "x11") && strcmp(m.session, "fbdev"))) {
        fprintf(stderr, "hug3: manifest missing/unsupported session\n");
        return -1;
    }
    if (json_find_string(j, mlen, "entry", m.entry, sizeof(m.entry)) < 0 ||
        !h3_path_ok((const uint8_t *)m.entry, strlen(m.entry))) {
        fprintf(stderr, "hug3: manifest missing/invalid entry\n");
        return -1;
    }
    if (json_find_uint(j, mlen, "min_memory_mb", &mm) < 0 || mm == 0 || mm > 1048576UL) {
        fprintf(stderr, "hug3: manifest missing/invalid min_memory_mb\n");
        return -1;
    }
    m.has_icon = (json_find_string(j, mlen, "icon", m.icon, sizeof(m.icon)) == 0);
    if (m.has_icon) {
        if (!h3_path_ok((const uint8_t *)m.icon, strlen(m.icon))) {
            fprintf(stderr, "hug3: manifest invalid icon path\n");
            return -1;
        }
    } else {
        m.icon[0] = 0;
    }
    if (h3_parse_requires_array(j, mlen, m.requires, sizeof(m.requires)) < 0) {
        fprintf(stderr, "hug3: manifest invalid requires (expect array of runtime-* tokens)\n");
        return -1;
    }
    m.version_code = vc;
    m.min_memory_mb = mm;
    if (out) *out = m;
    return 0;
}

static int h3_zero_gap(int fd, uint64_t start, uint64_t end)
{
    if (end < start || end - start > 7) return -1;
    uint8_t z[8];
    size_t n = (size_t)(end - start);
    if (n == 0) return 0;
    if (pread_exact(fd, start, z, n) < 0) return -1;
    for (size_t i = 0; i < n; i++) if (z[i] != 0) return -1;
    return 0;
}

static void h3_meta_close(h3_meta_t *m)
{
    if (m->fd >= 0) close(m->fd);
    free(m->manifest);
    free(m->index);
    m->fd = -1;
    m->manifest = NULL;
    m->index = NULL;
}

static int h3_cmp_path_ptrs(const void *a, const void *b)
{
    const uint8_t *pa = *(const uint8_t *const *)a;
    const uint8_t *pb = *(const uint8_t *const *)b;
    uint16_t la = rd16(pa);
    uint16_t lb = rd16(pb);
    size_t n = la < lb ? la : lb;
    int c = memcmp(pa + 2, pb + 2, n);
    if (c) return c;
    return (la > lb) - (la < lb);
}

/* Validate index tables and paths. Uses h->index/h->index_size. */
static int h3_validate_index(h3_meta_t *h)
{
    const uint8_t *ix = h->index;
    if (!ix || h->index_size < 24 || h->index_size > H3_INDEX_MAX) return -1;
    if (memcmp(ix, "HG3I", 4)) {
        fprintf(stderr, "hug3: index magic mismatch\n");
        return -1;
    }
    uint32_t fc = rd32(ix + 4), bc = rd32(ix + 8), pb = rd32(ix + 12);
    uint32_t iflags = rd32(ix + 16), ires = rd32(ix + 20);
    if (fc < 1 || fc > H3_FILES_MAX) { fprintf(stderr, "hug3: file_count out of range\n"); return -1; }
    if (bc > H3_BLOCKS_MAX) { fprintf(stderr, "hug3: block_count out of range\n"); return -1; }
    if (pb < 1 || pb > H3_PATH_BLOB_MAX) { fprintf(stderr, "hug3: path_blob_size out of range\n"); return -1; }
    if (iflags != 0 || ires != 0) { fprintf(stderr, "hug3: index reserved/flags nonzero\n"); return -1; }
    uint64_t files_off = 24;
    uint64_t blocks_off = files_off + (uint64_t)fc * 32u;
    uint64_t paths_off = blocks_off + (uint64_t)bc * 24u;
    uint64_t need = paths_off + pb;
    if (need != h->index_size) {
        fprintf(stderr, "hug3: index_size mismatch (got %llu want %llu)\n",
                (unsigned long long)h->index_size, (unsigned long long)need);
        return -1;
    }
    h->file_count = fc;
    h->block_count = bc;
    h->path_blob_size = pb;
    h->files_off = files_off;
    h->blocks_off = blocks_off;
    h->paths_off = paths_off;

    uint64_t exp_first = 0;
    uint64_t data_run = 0;
    uint64_t path_pos = 0;
    uint8_t **ptrs = (uint8_t **)malloc((size_t)fc * sizeof(uint8_t *));
    if (!ptrs) return -1;

    for (uint32_t i = 0; i < fc; i++) {
        const uint8_t *fe = ix + files_off + (uint64_t)i * 32u;
        uint16_t plen = rd16(fe + 0);
        uint16_t fflags = rd16(fe + 2);
        uint32_t first = rd32(fe + 4);
        uint32_t nblk = rd32(fe + 8);
        uint32_t r1 = rd32(fe + 12);
        uint64_t fsize = rd64(fe + 16);
        uint32_t fcrc = rd32(fe + 24);
        uint32_t r2 = rd32(fe + 28);
        if (plen < 1 || plen > H3_PATH_MAX || (fflags & ~1u) || r1 || r2) {
            fprintf(stderr, "hug3: file[%u] header invalid\n", i);
            free(ptrs); return -1;
        }
        if ((uint64_t)first != exp_first || (uint64_t)first + nblk > bc) {
            fprintf(stderr, "hug3: file[%u] block range not contiguous\n", i);
            free(ptrs); return -1;
        }
        if (path_pos + plen > pb) {
            fprintf(stderr, "hug3: file[%u] path exceeds path blob\n", i);
            free(ptrs); return -1;
        }
        const uint8_t *np = ix + paths_off + path_pos;
        if (!h3_path_ok(np, plen)) {
            fprintf(stderr, "hug3: file[%u] invalid path\n", i);
            free(ptrs); return -1;
        }
        path_pos += plen;

        uint64_t sum = 0;
        for (uint32_t b = 0; b < nblk; b++) {
            const uint8_t *be = ix + blocks_off + ((uint64_t)first + b) * 24u;
            uint64_t boff = rd64(be + 0);
            uint32_t stored = rd32(be + 8);
            uint32_t raw = rd32(be + 12);
            uint32_t bflags = rd32(be + 16);
            if (raw < 1 || raw > H3_BLOCK_MAX || stored < 1 || stored > H3_BLOCK_MAX ||
                (bflags & ~1u)) {
                fprintf(stderr, "hug3: block[%llu] size/flags invalid\n",
                        (unsigned long long)((uint64_t)first + b));
                free(ptrs); return -1;
            }
            if (bflags & 1u) {
                if (stored >= raw) {
                    fprintf(stderr, "hug3: compressed block[%llu] not smaller than raw\n",
                            (unsigned long long)((uint64_t)first + b));
                    free(ptrs); return -1;
                }
            } else if (stored != raw) {
                fprintf(stderr, "hug3: raw block[%llu] stored_size != raw_size\n",
                        (unsigned long long)((uint64_t)first + b));
                free(ptrs); return -1;
            }
            if (boff != data_run) {
                fprintf(stderr, "hug3: block[%llu] offset not contiguous\n",
                        (unsigned long long)((uint64_t)first + b));
                free(ptrs); return -1;
            }
            data_run += stored;
            if (data_run > h->data_size || data_run < boff) {
                fprintf(stderr, "hug3: block[%llu] exceeds data_size\n",
                        (unsigned long long)((uint64_t)first + b));
                free(ptrs); return -1;
            }
            sum += raw;
            if (sum < raw) { free(ptrs); return -1; }
        }
        if (nblk == 0) {
            if (fsize != 0 || fcrc != 0) {
                fprintf(stderr, "hug3: empty file[%u] has nonzero size/crc\n", i);
                free(ptrs); return -1;
            }
        } else if (sum != fsize) {
            fprintf(stderr, "hug3: file[%u] size mismatch\n", i);
            free(ptrs); return -1;
        }
        exp_first += nblk;
        /* Temporarily prefix each path pointer with length for qsort checks. */
        ptrs[i] = (uint8_t *)np;
    }
    if (path_pos != pb || exp_first != bc || data_run != h->data_size) {
        fprintf(stderr, "hug3: index totals mismatch\n");
        free(ptrs); return -1;
    }

    /* Duplicate / file-vs-directory prefix detection.
     * Build [u16 len][path bytes] copies to reuse comparator. */
    uint8_t **cps = (uint8_t **)malloc((size_t)fc * sizeof(uint8_t *));
    if (!cps) { free(ptrs); return -1; }
    for (uint32_t i = 0; i < fc; i++) {
        uint16_t plen = rd16(ix + files_off + (uint64_t)i * 32u);
        uint8_t *c = (uint8_t *)malloc((size_t)plen + 2);
        if (!c) { for (uint32_t k = 0; k < i; k++) free(cps[k]); free(cps); free(ptrs); return -1; }
        rd16(ix + files_off + (uint64_t)i * 32u); /* plen already */
        c[0] = (uint8_t)plen; c[1] = (uint8_t)(plen >> 8);
        memcpy(c + 2, ptrs[i], plen);
        cps[i] = c;
    }
    qsort(cps, fc, sizeof(uint8_t *), h3_cmp_path_ptrs);
    int bad = 0;
    for (uint32_t i = 1; i < fc; i++) {
        uint16_t la = rd16(cps[i - 1]), lb = rd16(cps[i]);
        if (la <= lb && !memcmp(cps[i - 1] + 2, cps[i] + 2, la) &&
            (la == lb || cps[i][2 + la] == '/')) {
            fprintf(stderr, "hug3: duplicate or prefix-conflicting path at file[%u]\n", i);
            bad = 1;
            break;
        }
    }
    for (uint32_t i = 0; i < fc; i++) free(cps[i]);
    free(cps);
    free(ptrs);
    return bad ? -1 : 0;
}

static int h3_find_file(h3_meta_t *h, const char *path, uint16_t *flags_out,
                        uint64_t *size_out, uint32_t *idx_out)
{
    size_t pl = strlen(path);
    uint64_t poff = 0;
    for (uint32_t i = 0; i < h->file_count; i++) {
        const uint8_t *fe = h->index + h->files_off + (uint64_t)i * 32u;
        uint16_t len = rd16(fe);
        if (len == pl && !memcmp(h->index + h->paths_off + poff, path, pl)) {
            if (flags_out) *flags_out = rd16(fe + 2);
            if (size_out) *size_out = rd64(fe + 16);
            if (idx_out) *idx_out = i;
            return 0;
        }
        poff += len;
    }
    return -1;
}

static const uint8_t *h3_file_entry(const h3_meta_t *h, uint32_t i);
static const uint8_t *h3_block_entry(const h3_meta_t *h, uint32_t i);
static const uint8_t *h3_read_block(const h3_meta_t *h, uint32_t bi,
                                    uint8_t *rawbuf, uint8_t *srcbuf);

static int h3_arch_contains(const char *csv, const char *a)
{
    size_t al = strlen(a);
    const char *p = csv;
    while (*p) {
        const char *e = strchr(p, ',');
        size_t n = e ? (size_t)(e - p) : strlen(p);
        if (n == al && !memcmp(p, a, al)) return 1;
        if (!e) break;
        p = e + 1;
    }
    return 0;
}

/* Validate the entry ELF header against manifest runtime/target_arch. */
static int h3_check_entry_arch(const h3_manifest_t *mf, const uint8_t *eh, size_t n)
{
    if (!eh || n < 20 || memcmp(eh, "\x7f" "ELF", 4)) {
        fprintf(stderr, "hug3: entry is not an ELF file\n");
        return -1;
    }
    uint8_t cls = eh[4], data = eh[5];
    uint16_t em = rd16(eh + 18);
    const char *arch = NULL;
    if (data != 1) {
        fprintf(stderr, "hug3: entry ELF is not little-endian\n");
        return -1;
    }
    if (cls == 2 && em == 62) arch = "x86_64";
    else if (cls == 2 && em == 183) arch = "arm64";
    else if (cls == 1 && em == 3) arch = "i386";
    else {
        fprintf(stderr, "hug3: entry ELF class/machine unsupported (class=%u machine=%u)\n", cls, em);
        return -1;
    }
    if (!h3_arch_contains(mf->arch, arch)) {
        fprintf(stderr, "hug3: entry arch %s not declared in target_arch\n", arch);
        return -1;
    }
    if (!strcmp(mf->runtime, "native64")) {
        if (!strcmp(arch, "i386")) {
            fprintf(stderr, "hug3: native64 entry must be ELF64 x86_64/arm64\n");
            return -1;
        }
    } else if (!strcmp(mf->runtime, "linux32")) {
        if (strcmp(arch, "i386")) {
            fprintf(stderr, "hug3: linux32 entry must be ELF32 i386\n");
            return -1;
        }
    } else { /* linux64 / session-x11 */
        if (strcmp(arch, "x86_64")) {
            fprintf(stderr, "hug3: %s entry must be ELF64 x86_64\n", mf->runtime);
            return -1;
        }
    }
    return 0;
}

static int h3_check_entry_arch_file(const h3_manifest_t *mf, const char *path)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    uint8_t eh[64];
    ssize_t r = read(fd, eh, sizeof(eh));
    close(fd);
    if (r < 20) {
        fprintf(stderr, "hug3: entry ELF header too short\n");
        return -1;
    }
    return h3_check_entry_arch(mf, eh, (size_t)r);
}

static int h3_open_meta(const char *path, h3_meta_t *m)
{
    memset(m, 0, sizeof(*m));
    m->fd = -1;
    int fd = open(path, O_RDONLY);
    if (fd < 0) {
        fprintf(stderr, "hug3: cannot open %s: %s\n", path, strerror(errno));
        return -1;
    }
    struct stat st;
    if (fstat(fd, &st) < 0 || st.st_size < (off_t)H3_HEADER_SIZE) {
        fprintf(stderr, "hug3: file too small or stat failed\n");
        close(fd); return -1;
    }
    uint8_t hdr[H3_HEADER_SIZE];
    if (pread_exact(fd, 0, hdr, sizeof(hdr)) < 0) {
        fprintf(stderr, "hug3: cannot read header\n");
        close(fd); return -1;
    }
    if (memcmp(hdr, "HUG3", 4) || rd16(hdr + 4) != 3) {
        fprintf(stderr, "hug3: bad magic/version\n");
        close(fd); return -1;
    }
    uint16_t flags = rd16(hdr + 6);
    uint32_t header_size = rd32(hdr + 8);
    uint32_t manifest_version = rd32(hdr + 12);
    uint64_t file_size = rd64(hdr + 16);
    uint64_t manifest_offset = rd64(hdr + 24);
    uint32_t manifest_size = rd32(hdr + 32);
    uint32_t manifest_crc = rd32(hdr + 36);
    uint64_t index_offset = rd64(hdr + 40);
    uint64_t index_size = rd64(hdr + 48);
    uint64_t data_offset = rd64(hdr + 56);
    uint64_t data_size = rd64(hdr + 64);
    uint64_t sig_offset = rd64(hdr + 72);
    uint32_t sig_size = rd32(hdr + 80);
    if (flags & ~1u) { fprintf(stderr, "hug3: header flags reserved bits set\n"); close(fd); return -1; }
    for (int i = 84; i < 96; i++) {
        if (hdr[i] != 0) { fprintf(stderr, "hug3: header reserved bytes nonzero\n"); close(fd); return -1; }
    }
    if (header_size != H3_HEADER_SIZE || manifest_version != 1) {
        fprintf(stderr, "hug3: header_size/manifest_version invalid\n"); close(fd); return -1;
    }
    if (file_size != (uint64_t)st.st_size) {
        fprintf(stderr, "hug3: file_size %llu != actual %llu\n",
                (unsigned long long)file_size, (unsigned long long)st.st_size);
        close(fd); return -1;
    }
    if (manifest_offset < H3_HEADER_SIZE || (manifest_offset & 7u) ||
        manifest_offset > file_size || manifest_size == 0 || manifest_size > H3_MANIFEST_MAX ||
        manifest_size > file_size - manifest_offset) {
        fprintf(stderr, "hug3: invalid manifest segment\n"); close(fd); return -1;
    }
    if (h3_zero_gap(fd, H3_HEADER_SIZE, manifest_offset) < 0) {
        fprintf(stderr, "hug3: bad padding before manifest\n"); close(fd); return -1;
    }
    if ((index_offset & 7u) || index_offset < manifest_offset + manifest_size ||
        index_offset > file_size || index_size < 24 || index_size > H3_INDEX_MAX ||
        index_size > file_size - index_offset) {
        fprintf(stderr, "hug3: invalid index segment\n"); close(fd); return -1;
    }
    if (h3_zero_gap(fd, manifest_offset + manifest_size, index_offset) < 0) {
        fprintf(stderr, "hug3: bad padding before index\n"); close(fd); return -1;
    }
    if ((data_offset & 7u) || data_offset < index_offset + index_size ||
        data_offset > file_size || data_size > file_size - data_offset) {
        fprintf(stderr, "hug3: invalid data segment\n"); close(fd); return -1;
    }
    if (h3_zero_gap(fd, index_offset + index_size, data_offset) < 0) {
        fprintf(stderr, "hug3: bad padding before data\n"); close(fd); return -1;
    }
    if (flags & 1u) {
        if (sig_size < H3_SIG_REC || sig_size > H3_SIG_MAX || (sig_size % H3_SIG_REC) ||
            (sig_offset & 7u) || sig_offset < data_offset + data_size ||
            sig_offset > file_size || sig_size > file_size - sig_offset ||
            file_size != sig_offset + sig_size) {
            fprintf(stderr, "hug3: invalid signature segment\n"); close(fd); return -1;
        }
        if (h3_zero_gap(fd, data_offset + data_size, sig_offset) < 0) {
            fprintf(stderr, "hug3: bad padding before signature\n"); close(fd); return -1;
        }
        uint8_t *sig = (uint8_t *)malloc(sig_size);
        if (!sig || pread_exact(fd, sig_offset, sig, sig_size) < 0) {
            free(sig); close(fd); fprintf(stderr, "hug3: cannot read signature records\n"); return -1;
        }
        uint32_t nrec = sig_size / H3_SIG_REC;
        for (uint32_t i = 0; i < nrec; i++) {
            for (uint32_t k = 0; k < i; k++) {
                if (!memcmp(sig + i * H3_SIG_REC, sig + k * H3_SIG_REC, 16)) {
                    free(sig); close(fd);
                    fprintf(stderr, "hug3: duplicate signature key_id\n"); return -1;
                }
            }
        }
        free(sig);
    } else if (sig_offset != 0 || sig_size != 0) {
        fprintf(stderr, "hug3: unsigned package has signature fields\n"); close(fd); return -1;
    } else if (file_size != data_offset + data_size) {
        fprintf(stderr, "hug3: trailing bytes after data\n"); close(fd); return -1;
    }

    uint8_t *mf = (uint8_t *)malloc(manifest_size);
    uint8_t *ix = (uint8_t *)malloc((size_t)index_size);
    if (!mf || !ix) {
        free(mf); free(ix); close(fd); fprintf(stderr, "hug3: out of memory\n"); return -1;
    }
    if (pread_exact(fd, manifest_offset, mf, manifest_size) < 0 ||
        pread_exact(fd, index_offset, ix, (size_t)index_size) < 0) {
        free(mf); free(ix); close(fd); fprintf(stderr, "hug3: cannot read metadata\n"); return -1;
    }
    uint32_t calc = crc32_ieee(mf, manifest_size);
    if (calc != manifest_crc) {
        free(mf); free(ix); close(fd);
        fprintf(stderr, "hug3: manifest CRC32 mismatch (got %08x want %08x)\n", calc, manifest_crc);
        return -1;
    }
    if (h3_manifest_validate(mf, manifest_size, &m->mf) < 0) {
        free(mf); free(ix); close(fd); return -1;
    }
    m->fd = fd;
    m->file_size = file_size;
    m->flags = flags;
    m->manifest_offset = manifest_offset;
    m->manifest_size = manifest_size;
    m->manifest_crc32 = manifest_crc;
    m->index_offset = index_offset;
    m->index_size = index_size;
    m->data_offset = data_offset;
    m->data_size = data_size;
    m->signature_offset = sig_offset;
    m->signature_size = sig_size;
    m->manifest = mf;
    m->index = ix;
    if (h3_validate_index(m) < 0) {
        h3_meta_close(m);
        return -1;
    }
    /* entry must exist, be executable, non-empty and match runtime arch; icon must exist. */
    uint16_t eflags = 0; uint64_t esize = 0; uint32_t eidx = 0;
    if (h3_find_file(m, m->mf.entry, &eflags, &esize, &eidx) < 0 || !(eflags & 1u) || esize == 0) {
        fprintf(stderr, "hug3: entry %s missing, non-executable or empty\n", m->mf.entry);
        h3_meta_close(m);
        return -1;
    }
    {
        uint8_t *rb = (uint8_t *)malloc(H3_BLOCK_MAX);
        uint8_t *sb = (uint8_t *)malloc(H3_BLOCK_MAX);
        const uint8_t *fe = h3_file_entry(m, eidx);
        uint32_t first = rd32(fe + 4);
        const uint8_t *bp = (rb && sb) ? h3_read_block(m, first, rb, sb) : NULL;
        size_t bn = bp ? rd32(h3_block_entry(m, first) + 12) : 0;
        int arc = bp ? h3_check_entry_arch(&m->mf, bp, bn) : -1;
        free(rb); free(sb);
        if (arc < 0) {
            h3_meta_close(m);
            return -1;
        }
    }
    if (m->mf.has_icon) {
        uint16_t iflags = 0; uint64_t isize = 0;
        if (h3_find_file(m, m->mf.icon, &iflags, &isize, NULL) < 0) {
            fprintf(stderr, "hug3: icon %s not found in package\n", m->mf.icon);
            h3_meta_close(m);
            return -1;
        }
    }
    return 0;
}

static const uint8_t *h3_file_entry(const h3_meta_t *h, uint32_t i)
{
    return h->index + h->files_off + (uint64_t)i * 32u;
}
static const uint8_t *h3_block_entry(const h3_meta_t *h, uint32_t i)
{
    return h->index + h->blocks_off + (uint64_t)i * 24u;
}

/* Read a block into raw buffer (caller owns rawbuf and srcbuf of H3_BLOCK_MAX). */
static const uint8_t *h3_read_block(const h3_meta_t *h, uint32_t bi,
                                    uint8_t *rawbuf, uint8_t *srcbuf)
{
    const uint8_t *be = h3_block_entry(h, bi);
    uint64_t off = rd64(be);
    uint32_t stored = rd32(be + 8);
    uint32_t raw = rd32(be + 12);
    uint32_t bflags = rd32(be + 16);
    uint32_t want_crc = rd32(be + 20);
    uint64_t abs = h->data_offset + off;
    if (stored > H3_BLOCK_MAX || raw > H3_BLOCK_MAX) return NULL;
    if (!(bflags & 1u)) {
        if (stored != raw) return NULL;
        if (pread_exact(h->fd, abs, rawbuf, raw) < 0) return NULL;
    } else {
        if (stored >= raw) return NULL;
        if (pread_exact(h->fd, abs, srcbuf, stored) < 0) return NULL;
        uint32_t got = 0;
        if (inflate_zlib(srcbuf, stored, rawbuf, raw, &got) < 0 || got != raw) {
            fprintf(stderr, "hug3: block[%u] zlib inflate failed\n", bi);
            return NULL;
        }
    }
    uint32_t gotcrc = crc32_ieee(rawbuf, raw);
    if (gotcrc != want_crc) {
        fprintf(stderr, "hug3: block[%u] CRC32 mismatch (got %08x want %08x)\n", bi, gotcrc, want_crc);
        return NULL;
    }
    return rawbuf;
}

static int h3_verify_blocks(const h3_meta_t *h, int verbose)
{
    uint8_t *rawbuf = (uint8_t *)malloc(H3_BLOCK_MAX);
    uint8_t *srcbuf = (uint8_t *)malloc(H3_BLOCK_MAX);
    if (!rawbuf || !srcbuf) { free(rawbuf); free(srcbuf); return -1; }
    int rc = -1;
    for (uint32_t fi = 0; fi < h->file_count; fi++) {
        const uint8_t *fe = h3_file_entry(h, fi);
        uint32_t first = rd32(fe + 4);
        uint32_t nblk = rd32(fe + 8);
        uint32_t want_fcrc = rd32(fe + 24);
        uint32_t fcrc = 0;
        for (uint32_t b = 0; b < nblk; b++) {
            uint32_t bi = first + b;
            const uint8_t *bp = h3_read_block(h, bi, rawbuf, srcbuf);
            if (!bp) goto out;
            fcrc = crc32_update(fcrc, bp, rd32(h3_block_entry(h, bi) + 12));
        }
        if (nblk && fcrc != want_fcrc) {
            fprintf(stderr, "hug3: file[%u] CRC32 mismatch (got %08x want %08x)\n", fi, fcrc, want_fcrc);
            goto out;
        }
    }
    rc = 0;
out:
    free(rawbuf); free(srcbuf);
    if (rc == 0 && verbose) fprintf(stderr, "hug: verify HUG3 structural+CRC OK\n");
    return rc;
}

static const char *h3_sig_status(const h3_meta_t *h)
{
    if (!(h->flags & 1u)) return "unsigned";
    return "signed-unverified(no trusted key)";
}

static void h3_print_info(const h3_meta_t *h)
{
    printf("format: HUG3\n");
    printf("app_id: %s\n", h->mf.app_id);
    printf("app_name: %s\n", h->mf.app_name);
    printf("version: %s (version_code=%lu)\n", h->mf.version, h->mf.version_code);
    printf("runtime: %s session: %s\n", h->mf.runtime, h->mf.session);
    printf("target_arch: %s\n", h->mf.arch);
    printf("entry: %s\n", h->mf.entry);
    if (h->mf.requires[0]) printf("requires: %s\n", h->mf.requires);
    printf("files: %u blocks: %u\n", h->file_count, h->block_count);
    printf("manifest: offset=%llu size=%u crc32=%08x\n",
           (unsigned long long)h->manifest_offset, h->manifest_size, h->manifest_crc32);
    printf("index: offset=%llu size=%llu\n",
           (unsigned long long)h->index_offset, (unsigned long long)h->index_size);
    printf("data: offset=%llu stored=%llu\n",
           (unsigned long long)h->data_offset, (unsigned long long)h->data_size);
    printf("signature: %s\n", h3_sig_status(h));
}

static int cmd_info_hug3(const char *path)
{
    h3_meta_t m;
    if (h3_open_meta(path, &m) < 0) return 1;
    int rc = h3_verify_blocks(&m, 0);
    if (rc == 0) h3_print_info(&m);
    h3_meta_close(&m);
    return rc == 0 ? 0 : 1;
}

static int cmd_verify_hug3(const char *path)
{
    h3_meta_t m;
    if (h3_open_meta(path, &m) < 0) return 1;
    int rc = h3_verify_blocks(&m, 0);
    if (rc == 0) {
        printf("HUG3 VERIFY OK (files=%u, blocks=%u, data=%llu, signature=%s)\n",
               m.file_count, m.block_count, (unsigned long long)m.data_size, h3_sig_status(&m));
    }
    h3_meta_close(&m);
    return rc == 0 ? 0 : 1;
}

/* Unpack validated metadata into directory, streaming and checking every block/file. */
static int h3_unpack_meta(h3_meta_t *h, const char *outdir)
{
    if (mkdir_p(outdir) < 0) {
        fprintf(stderr, "hug3: cannot create %s\n", outdir);
        return -1;
    }
    if (write_manifest_to(outdir, h->manifest, h->manifest_size) < 0) {
        fprintf(stderr, "hug3: write manifest failed\n");
        return -1;
    }
    uint8_t *rawbuf = (uint8_t *)malloc(H3_BLOCK_MAX);
    uint8_t *srcbuf = (uint8_t *)malloc(H3_BLOCK_MAX);
    if (!rawbuf || !srcbuf) { free(rawbuf); free(srcbuf); return -1; }
    int rc = -1;
    uint64_t poff = 0;
    for (uint32_t fi = 0; fi < h->file_count; fi++) {
        const uint8_t *fe = h3_file_entry(h, fi);
        uint16_t plen = rd16(fe);
        uint16_t fflags = rd16(fe + 2);
        uint32_t first = rd32(fe + 4);
        uint32_t nblk = rd32(fe + 8);
        uint32_t want_fcrc = rd32(fe + 24);
        char rel[H3_PATH_MAX + 1];
        memcpy(rel, h->index + h->paths_off + poff, plen);
        rel[plen] = 0;
        poff += plen;
        char outp[512 + H3_PATH_MAX + 1];
        if (snprintf(outp, sizeof(outp), "%s/%s", outdir, rel) >= (int)sizeof(outp) ||
            path_parent_mkdir(outp) < 0) {
            fprintf(stderr, "hug3: cannot create parent for %s\n", rel);
            goto out;
        }
        mode_t mode = (fflags & 1u) ? 0755 : 0644;
        int ofd = open(outp, O_WRONLY | O_CREAT | O_TRUNC, mode);
        if (ofd < 0) {
            fprintf(stderr, "hug3: cannot write %s: %s\n", outp, strerror(errno));
            goto out;
        }
        uint32_t fcrc = 0;
        int bad = 0;
        for (uint32_t b = 0; b < nblk; b++) {
            uint32_t bi = first + b;
            const uint8_t *bp = h3_read_block(h, bi, rawbuf, srcbuf);
            if (!bp) { bad = 1; break; }
            uint32_t raw = rd32(h3_block_entry(h, bi) + 12);
            if (write_all(ofd, bp, raw) < 0) {
                fprintf(stderr, "hug3: write %s failed: %s\n", outp, strerror(errno));
                bad = 1; break;
            }
            fcrc = crc32_update(fcrc, bp, raw);
        }
        if (!bad && nblk && fcrc != want_fcrc) {
            fprintf(stderr, "hug3: file %s CRC32 mismatch (got %08x want %08x)\n", rel, fcrc, want_fcrc);
            bad = 1;
        }
        if (!bad) {
            if (fsync(ofd) < 0 && errno != EINVAL && errno != ENOSYS && errno != EROFS) bad = 1;
        }
        close(ofd);
        if (bad) { unlink(outp); goto out; }
        chmod(outp, mode);
    }
    rc = 0;
out:
    free(rawbuf); free(srcbuf);
    return rc;
}

static int cmd_unpack_hug3(const char *path, const char *outdir)
{
    h3_meta_t m;
    if (h3_open_meta(path, &m) < 0) return 1;
    int rc = h3_unpack_meta(&m, outdir);
    if (rc == 0)
        printf("HUG3 UNPACK OK -> %s (files=%u, blocks=%u)\n", outdir, m.file_count, m.block_count);
    h3_meta_close(&m);
    return rc == 0 ? 0 : 1;
}

static int h3_cmp_src(const void *a, const void *b)
{
    const h3_src_t *sa = (const h3_src_t *)a;
    const h3_src_t *sb = (const h3_src_t *)b;
    return strcmp(sa->rel, sb->rel);
}

static int h3_collect_dir(const char *root, const char *rel, h3_src_t **arr,
                          size_t *count, size_t *cap, const char *outpath)
{
    char full[512 + H3_PATH_MAX + 1];
    if (rel[0]) {
        if (snprintf(full, sizeof(full), "%s/%s", root, rel) >= (int)sizeof(full)) return -1;
    } else {
        if (snprintf(full, sizeof(full), "%s", root) >= (int)sizeof(full)) return -1;
    }
    DIR *d = opendir(full);
    if (!d) { fprintf(stderr, "hug3: cannot open dir %s: %s\n", full, strerror(errno)); return -1; }
    int rc = 0;
    struct dirent *e;
    while ((e = readdir(d))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        char child_rel[H3_PATH_MAX + 1];
        if (rel[0]) {
            if (snprintf(child_rel, sizeof(child_rel), "%s/%s", rel, e->d_name) >= (int)sizeof(child_rel)) {
                fprintf(stderr, "hug3: path too long\n"); rc = -1; break;
            }
        } else {
            if (snprintf(child_rel, sizeof(child_rel), "%s", e->d_name) >= (int)sizeof(child_rel)) {
                fprintf(stderr, "hug3: path too long\n"); rc = -1; break;
            }
        }
        if (rel[0] == 0 && !strcmp(e->d_name, "manifest.json")) continue;
        if (!h3_path_ok((const uint8_t *)child_rel, strlen(child_rel))) {
            fprintf(stderr, "hug3: unsafe path in source tree: %s\n", child_rel);
            rc = -1; break;
        }
        char child_full[512 + H3_PATH_MAX + 1];
        if (snprintf(child_full, sizeof(child_full), "%s/%s", root, child_rel) >= (int)sizeof(child_full)) {
            rc = -1; break;
        }
        struct stat st;
        if (lstat(child_full, &st) < 0) {
            fprintf(stderr, "hug3: lstat %s failed: %s\n", child_full, strerror(errno));
            rc = -1; break;
        }
        if (S_ISDIR(st.st_mode)) {
            rc = h3_collect_dir(root, child_rel, arr, count, cap, outpath);
            if (rc < 0) break;
        } else if (S_ISREG(st.st_mode)) {
            if (!strcmp(child_full, outpath)) continue;
            if (*count >= H3_FILES_MAX) {
                fprintf(stderr, "hug3: file_count exceeds %u\n", H3_FILES_MAX);
                rc = -1; break;
            }
            if (st.st_size < 0) { rc = -1; break; }
            if (*count == *cap) {
                size_t nc = *cap ? *cap * 2 : 64;
                if (nc > H3_FILES_MAX) nc = H3_FILES_MAX;
                h3_src_t *na = (h3_src_t *)realloc(*arr, nc * sizeof(h3_src_t));
                if (!na) { rc = -1; break; }
                *arr = na; *cap = nc;
            }
            h3_src_t *s = &(*arr)[*count];
            memset(s, 0, sizeof(*s));
            s->rel = (char *)malloc(strlen(child_rel) + 1);
            s->full = (char *)malloc(strlen(child_full) + 1);
            if (!s->rel || !s->full) { free(s->rel); free(s->full); rc = -1; break; }
            strcpy(s->rel, child_rel);
            strcpy(s->full, child_full);
            s->size = (uint64_t)st.st_size;
            s->mode = (uint32_t)st.st_mode;
            (*count)++;
        } else {
            fprintf(stderr, "hug3: unsupported non-regular file: %s\n", child_rel);
            rc = -1; break;
        }
    }
    closedir(d);
    return rc;
}

static void h3_free_srcs(h3_src_t *arr, size_t count)
{
    for (size_t i = 0; i < count; i++) free(arr[i].rel), free(arr[i].full);
    free(arr);
}

/* Scan files to compute CRCs and block table (all blocks stored raw). */
static int h3_prepare_blocks(h3_src_t *files, size_t nfiles, uint8_t **blocks_out,
                             uint32_t *total_blocks_out, uint64_t *data_size_out)
{
    uint64_t total_blocks = 0;
    for (size_t i = 0; i < nfiles; i++) {
        total_blocks += (files[i].size + H3_CHUNK - 1) / H3_CHUNK;
        if (total_blocks > H3_BLOCKS_MAX) {
            fprintf(stderr, "hug3: block_count exceeds %u\n", H3_BLOCKS_MAX);
            return -1;
        }
    }
    uint8_t *blocks = NULL;
    if (total_blocks) {
        blocks = (uint8_t *)calloc((size_t)total_blocks, 24);
        if (!blocks) return -1;
    }
    uint8_t *buf = (uint8_t *)malloc(H3_CHUNK);
    if (!buf) { free(blocks); return -1; }
    uint64_t doff = 0;
    uint32_t bi = 0;
    int rc = -1;
    for (size_t i = 0; i < nfiles; i++) {
        files[i].first_block = bi;
        files[i].block_count = (uint32_t)((files[i].size + H3_CHUNK - 1) / H3_CHUNK);
        int fd = open(files[i].full, O_RDONLY);
        if (fd < 0) {
            fprintf(stderr, "hug3: cannot read %s: %s\n", files[i].full, strerror(errno));
            goto out;
        }
        uint64_t left = files[i].size;
        uint32_t fcrc = 0;
        for (uint32_t b = 0; b < files[i].block_count; b++) {
            uint32_t chunk = left > H3_CHUNK ? H3_CHUNK : (uint32_t)left;
            if (pread_exact(fd, (uint64_t)b * H3_CHUNK, buf, chunk) < 0) {
                fprintf(stderr, "hug3: read %s failed\n", files[i].full);
                close(fd); goto out;
            }
            uint8_t *be = blocks + (size_t)bi * 24;
            wr64(be + 0, doff);
            wr32(be + 8, chunk);
            wr32(be + 12, chunk);
            wr32(be + 16, 0);
            wr32(be + 20, crc32_ieee(buf, chunk));
            fcrc = crc32_update(fcrc, buf, chunk);
            doff += chunk;
            left -= chunk;
            bi++;
        }
        close(fd);
        if (left != 0) { rc = -1; goto out; }
        files[i].crc = fcrc;
    }
    *blocks_out = blocks;
    *total_blocks_out = (uint32_t)total_blocks;
    *data_size_out = doff;
    blocks = NULL;
    rc = 0;
out:
    free(buf);
    free(blocks);
    return rc;
}

static int cmd_pack_hug3(const char *dir, const char *outpath)
{
    char mpath[768];
    if (snprintf(mpath, sizeof(mpath), "%s/manifest.json", dir) >= (int)sizeof(mpath)) return 1;
    size_t mlen = 0;
    uint8_t *mf = load_file(mpath, &mlen);
    if (!mf) { fprintf(stderr, "hug3: cannot read %s: %s\n", mpath, strerror(errno)); return 1; }
    if (mlen == 0 || mlen > H3_MANIFEST_MAX) {
        fprintf(stderr, "hug3: manifest size invalid\n"); free(mf); return 1;
    }
    h3_manifest_t mi;
    if (h3_manifest_validate(mf, mlen, &mi) < 0) { free(mf); return 1; }

    h3_src_t *files = NULL;
    size_t nfiles = 0, cap = 0;
    if (h3_collect_dir(dir, "", &files, &nfiles, &cap, outpath) < 0) {
        h3_free_srcs(files, nfiles);
        free(mf);
        return 1;
    }
    if (nfiles == 0) {
        fprintf(stderr, "hug3: source tree has no files\n");
        free(files);
        free(mf);
        return 1;
    }
    qsort(files, nfiles, sizeof(h3_src_t), h3_cmp_src);
    /* Entry must exist and be executable; icon must exist when declared. */
    int entry_found = 0, icon_found = !mi.has_icon;
    uint64_t path_blob = 0;
    for (size_t i = 0; i < nfiles; i++) {
        if (!strcmp(files[i].rel, mi.entry)) {
            entry_found = 1;
            if (!(files[i].mode & 0111)) {
                fprintf(stderr, "hug3: entry %s is not executable\n", mi.entry);
                h3_free_srcs(files, nfiles); free(mf); return 1;
            }
            if (files[i].size == 0) {
                fprintf(stderr, "hug3: entry %s is empty\n", mi.entry);
                h3_free_srcs(files, nfiles); free(mf); return 1;
            }
            if (h3_check_entry_arch_file(&mi, files[i].full) < 0) {
                h3_free_srcs(files, nfiles); free(mf); return 1;
            }
        }
        if (mi.has_icon && !strcmp(files[i].rel, mi.icon)) icon_found = 1;
        path_blob += strlen(files[i].rel);
        if (path_blob > H3_PATH_BLOB_MAX) {
            fprintf(stderr, "hug3: path blob exceeds limit\n");
            h3_free_srcs(files, nfiles); free(mf); return 1;
        }
    }
    if (!entry_found) {
        fprintf(stderr, "hug3: entry %s not found in source tree\n", mi.entry);
        h3_free_srcs(files, nfiles); free(mf); return 1;
    }
    if (!icon_found) {
        fprintf(stderr, "hug3: icon %s not found in source tree\n", mi.icon);
        h3_free_srcs(files, nfiles); free(mf); return 1;
    }

    uint8_t *blocks = NULL;
    uint32_t total_blocks = 0;
    uint64_t data_size = 0;
    if (h3_prepare_blocks(files, nfiles, &blocks, &total_blocks, &data_size) < 0) {
        h3_free_srcs(files, nfiles); free(mf); return 1;
    }
    uint64_t index_size = 24u + (uint64_t)nfiles * 32u + (uint64_t)total_blocks * 24u + path_blob;
    if (index_size > H3_INDEX_MAX) {
        fprintf(stderr, "hug3: index size %llu exceeds limit\n", (unsigned long long)index_size);
        free(blocks); h3_free_srcs(files, nfiles); free(mf); return 1;
    }
    uint8_t *index = (uint8_t *)calloc(1, (size_t)index_size);
    if (!index) { free(blocks); h3_free_srcs(files, nfiles); free(mf); return 1; }
    memcpy(index, "HG3I", 4);
    wr32(index + 4, (uint32_t)nfiles);
    wr32(index + 8, total_blocks);
    wr32(index + 12, (uint32_t)path_blob);
    uint64_t foff = 24;
    uint64_t boff = 24 + (uint64_t)nfiles * 32u;
    uint64_t poff = boff + (uint64_t)total_blocks * 24u;
    uint64_t pcur = 0;
    for (size_t i = 0; i < nfiles; i++) {
        uint16_t plen = (uint16_t)strlen(files[i].rel);
        uint8_t *fe = index + foff + (uint64_t)i * 32u;
        wr16(fe + 0, plen);
        wr16(fe + 2, (files[i].mode & 0111) ? 1u : 0u);
        wr32(fe + 4, files[i].first_block);
        wr32(fe + 8, files[i].block_count);
        wr64(fe + 16, files[i].size);
        wr32(fe + 24, files[i].crc);
        memcpy(index + poff + pcur, files[i].rel, plen);
        pcur += plen;
    }
    if (total_blocks) memcpy(index + boff, blocks, (size_t)total_blocks * 24u);
    free(blocks);

    uint64_t manifest_offset = H3_HEADER_SIZE;
    uint64_t index_offset = h3_align8(manifest_offset + mlen);
    uint64_t data_offset = h3_align8(index_offset + index_size);
    uint64_t file_size = data_offset + data_size;

    uint8_t *hdr = (uint8_t *)calloc(1, H3_HEADER_SIZE);
    if (!hdr) { free(index); h3_free_srcs(files, nfiles); free(mf); return 1; }
    memcpy(hdr, "HUG3", 4);
    wr16(hdr + 4, 3);
    wr16(hdr + 6, 0);
    wr32(hdr + 8, H3_HEADER_SIZE);
    wr32(hdr + 12, 1);
    wr64(hdr + 16, file_size);
    wr64(hdr + 24, manifest_offset);
    wr32(hdr + 32, (uint32_t)mlen);
    wr32(hdr + 36, crc32_ieee(mf, mlen));
    wr64(hdr + 40, index_offset);
    wr64(hdr + 48, index_size);
    wr64(hdr + 56, data_offset);
    wr64(hdr + 64, data_size);
    wr64(hdr + 72, 0);
    wr32(hdr + 80, 0);

    char tmp[1024];
    if (path_parent_mkdir(outpath) < 0 ||
        snprintf(tmp, sizeof(tmp), "%s.tmp.%ld", outpath, (long)getpid()) >= (int)sizeof(tmp)) {
        fprintf(stderr, "hug3: cannot prepare output path %s\n", outpath);
        free(hdr); free(index); h3_free_srcs(files, nfiles); free(mf); return 1;
    }
    unlink(tmp);
    int ofd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (ofd < 0) {
        fprintf(stderr, "hug3: cannot create %s: %s\n", tmp, strerror(errno));
        free(hdr); free(index); h3_free_srcs(files, nfiles); free(mf); return 1;
    }
    uint8_t zbuf[8] = {0};
    int ok = 0;
    if (write_all(ofd, hdr, H3_HEADER_SIZE) < 0) goto werr;
    if (write_all(ofd, mf, mlen) < 0) goto werr;
    if (write_all(ofd, zbuf, (size_t)h3_pad8(manifest_offset + mlen)) < 0) goto werr;
    if (write_all(ofd, index, (size_t)index_size) < 0) goto werr;
    if (write_all(ofd, zbuf, (size_t)h3_pad8(index_offset + index_size)) < 0) goto werr;
    {
        uint8_t *buf = (uint8_t *)malloc(H3_CHUNK);
        if (!buf) goto werr;
        for (size_t i = 0; i < nfiles; i++) {
            int ifd = open(files[i].full, O_RDONLY);
            if (ifd < 0) {
                fprintf(stderr, "hug3: cannot read %s: %s\n", files[i].full, strerror(errno));
                free(buf); goto werr;
            }
            uint64_t left = files[i].size;
            uint32_t b = 0;
            uint32_t check_crc = 0;
            while (left > 0) {
                uint32_t chunk = left > H3_CHUNK ? H3_CHUNK : (uint32_t)left;
                if (pread_exact(ifd, (uint64_t)b * H3_CHUNK, buf, chunk) < 0 ||
                    write_all(ofd, buf, chunk) < 0) {
                    fprintf(stderr, "hug3: copy %s failed: %s\n", files[i].full, strerror(errno));
                    close(ifd); free(buf); goto werr;
                }
                check_crc = crc32_update(check_crc, buf, chunk);
                left -= chunk;
                b++;
            }
            close(ifd);
            if (check_crc != files[i].crc) {
                fprintf(stderr, "hug3: source changed while packing: %s\n", files[i].full);
                free(buf); goto werr;
            }
        }
        free(buf);
    }
    if (fsync(ofd) < 0 && errno != EINVAL && errno != ENOSYS && errno != EROFS) goto werr;
    if (close(ofd) < 0) { ofd = -1; goto werr; }
    ofd = -1;
    if (rename(tmp, outpath) < 0) {
        fprintf(stderr, "hug3: rename %s -> %s failed: %s\n", tmp, outpath, strerror(errno));
        goto werr;
    }
    sync_dir_path(".");
    ok = 1;
werr:
    if (!ok) {
        if (ofd >= 0) close(ofd);
        unlink(tmp);
    }
    if (ok) {
        printf("HUG3 PACK OK file=%s total=%llu manifest=%zu index=%llu data=%llu files=%zu blocks=%u crc32=%08x\n",
               outpath, (unsigned long long)file_size, mlen, (unsigned long long)index_size,
               (unsigned long long)data_size, nfiles, total_blocks, rd32(hdr + 36));
    }
    free(hdr); free(index); h3_free_srcs(files, nfiles); free(mf);
    return ok ? 0 : 1;
}

static int cmd_pack_auto(const char *dir, const char *outpath)
{
    char mpath[768];
    if (snprintf(mpath, sizeof(mpath), "%s/manifest.json", dir) >= (int)sizeof(mpath)) return 1;
    size_t mlen = 0;
    uint8_t *mf = load_file(mpath, &mlen);
    if (!mf) { fprintf(stderr, "hug: cannot read %s: %s\n", mpath, strerror(errno)); return 1; }
    unsigned long mv = 0;
    int is3 = (json_find_uint((const char *)mf, mlen, "manifest_version", &mv) == 0 && mv == 1);
    free(mf);
    if (is3) return cmd_pack_hug3(dir, outpath);
    return cmd_pack(dir, outpath);
}

static int cmd_install_hug3(const char *path)
{
    const char *data = hepkg_data_root();
    struct stat dst;
    if (stat(data, &dst) < 0 || !S_ISDIR(dst.st_mode)) {
        fprintf(stderr, "hepkg: data partition not found: %s (mount/create /data first)\n", data);
        return 1;
    }
    h3_meta_t m;
    if (h3_open_meta(path, &m) < 0) return 1;
    /* Space check: sum unpacked file sizes + 1 MiB headroom. */
    uint64_t total_files = 0;
    for (uint32_t i = 0; i < m.file_count; i++) total_files += rd64(h3_file_entry(&m, i) + 16);
    struct statvfs sv;
    if (statvfs(data, &sv) == 0) {
        uint64_t avail = (uint64_t)sv.f_bavail * (uint64_t)(sv.f_frsize ? sv.f_frsize : sv.f_bsize);
        if (avail < total_files + 1024u * 1024u) {
            fprintf(stderr, "hepkg: insufficient space on %s (need %llu, avail %llu)\n",
                    data, (unsigned long long)(total_files + 1024u * 1024u), (unsigned long long)avail);
            h3_meta_close(&m); return 1;
        }
    }
    if (h3_verify_blocks(&m, 0) < 0) { h3_meta_close(&m); return 1; }

    char apps[512], staging_base[768], staging[1024], final[768], old[768];
    if (snprintf(apps, sizeof(apps), "%s/apps", data) >= (int)sizeof(apps) ||
        snprintf(staging_base, sizeof(staging_base), "%s/apps/.staging", data) >= (int)sizeof(staging_base)) {
        h3_meta_close(&m); return 1;
    }
    if (mkdir_p(apps) < 0) { fprintf(stderr, "hepkg: cannot create %s: %s\n", apps, strerror(errno)); h3_meta_close(&m); return 1; }
    if (mkdir_p(staging_base) < 0) { fprintf(stderr, "hepkg: cannot create %s: %s\n", staging_base, strerror(errno)); h3_meta_close(&m); return 1; }
    snprintf(staging, sizeof(staging), "%s/%s.%ld", staging_base, m.mf.app_id, (long)getpid());
    snprintf(final, sizeof(final), "%s/%s", apps, m.mf.app_id);
    snprintf(old, sizeof(old), "%s/.old.%s.%ld", apps, m.mf.app_id, (long)getpid());
    rm_rf(staging);
    if (mkdir_p(staging) < 0) { fprintf(stderr, "hepkg: cannot create staging: %s\n", strerror(errno)); h3_meta_close(&m); return 1; }

    if (h3_unpack_meta(&m, staging) < 0) {
        fprintf(stderr, "hepkg: unpack staging failed; cleaning up\n");
        rm_rf(staging);
        h3_meta_close(&m);
        return 1;
    }
    sync_dir_path(staging);
    rm_rf(old);
    int had_old = (rename(final, old) == 0);
    if (rename(staging, final) < 0) {
        int e = errno;
        if (had_old) rename(old, final);
        rm_rf(staging);
        fprintf(stderr, "hepkg: atomic swap failed: %s\n", strerror(e));
        h3_meta_close(&m);
        return 1;
    }
    sync_dir_path(apps);
    if (had_old) { rm_rf(old); sync_dir_path(apps); }

    char name[160], category[64] = "app";
    snprintf(name, sizeof(name), "%s", m.mf.app_name);
    const char *jm = (const char *)m.manifest;
    json_find_string(jm, m.manifest_size, "category", category, sizeof(category));
    clean_field(name); clean_field(category);
    char final_entry[512 + H3_PATH_MAX + 32], icon_abs[512 + H3_PATH_MAX + 32] = "";
    snprintf(final_entry, sizeof(final_entry), "%s/%s", final, m.mf.entry);
    if (m.mf.has_icon) snprintf(icon_abs, sizeof(icon_abs), "%s/%s", final, m.mf.icon);
    char line[16384];
    snprintf(line, sizeof(line), "%s\t%s\t%s\t%s\t%s\t%s\t%s\t%lu\t%s\n",
             m.mf.app_id, name, category, m.mf.runtime, m.mf.session,
             final_entry, icon_abs, m.mf.min_memory_mb, m.mf.requires);
    if (registry_update(m.mf.app_id, line, 0) < 0) {
        fprintf(stderr, "hepkg: installed files but registry update failed\n");
    }
    printf("HUG3 INSTALL OK app_id=%s\n", m.mf.app_id);
    printf("  root: %s\n", final);
    printf("  manifest: %s/manifest.json\n", final);
    printf("  entry: %s\n", final_entry);
    printf("  files: %u blocks: %u\n", m.file_count, m.block_count);
    printf("  registry: %s/apps/registry.tsv\n", data);
    h3_meta_close(&m);
    return 0;
}

/* ---------- SHA-256 (for app-source metadata) ---------- */
typedef struct {
    uint32_t h[8];
    uint64_t len;
    uint8_t buf[64];
    size_t n;
} sha256_ctx_t;

static const uint32_t sha256_k[64] = {
    0x428a2f98u,0x71374491u,0xb5c0fbcfu,0xe9b5dba5u,0x3956c25bu,0x59f111f1u,0x923f82a4u,0xab1c5ed5u,
    0xd807aa98u,0x12835b01u,0x243185beu,0x550c7dc3u,0x72be5d74u,0x80deb1feu,0x9bdc06a7u,0xc19bf174u,
    0xe49b69c1u,0xefbe4786u,0x0fc19dc6u,0x240ca1ccu,0x2de92c6fu,0x4a7484aau,0x5cb0a9dcu,0x76f988dau,
    0x983e5152u,0xa831c66du,0xb00327c8u,0xbf597fc7u,0xc6e00bf3u,0xd5a79147u,0x06ca6351u,0x14292967u,
    0x27b70a85u,0x2e1b2138u,0x4d2c6dfcu,0x53380d13u,0x650a7354u,0x766a0abbu,0x81c2c92eu,0x92722c85u,
    0xa2bfe8a1u,0xa81a664bu,0xc24b8b70u,0xc76c51a3u,0xd192e819u,0xd6990624u,0xf40e3585u,0x106aa070u,
    0x19a4c116u,0x1e376c08u,0x2748774cu,0x34b0bcb5u,0x391c0cb3u,0x4ed8aa4au,0x5b9cca4fu,0x682e6ff3u,
    0x748f82eeu,0x78a5636fu,0x84c87814u,0x8cc70208u,0x90befffau,0xa4506cebu,0xbef9a3f7u,0xc67178f2u
};

static uint32_t sha_rotr(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }

static void sha256_transform(sha256_ctx_t *c, const uint8_t *p)
{
    uint32_t w[64];
    for (int i = 0; i < 16; i++)
        w[i] = ((uint32_t)p[i*4] << 24) | ((uint32_t)p[i*4+1] << 16) |
               ((uint32_t)p[i*4+2] << 8) | (uint32_t)p[i*4+3];
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = sha_rotr(w[i-15], 7) ^ sha_rotr(w[i-15], 18) ^ (w[i-15] >> 3);
        uint32_t s1 = sha_rotr(w[i-2], 17) ^ sha_rotr(w[i-2], 19) ^ (w[i-2] >> 10);
        w[i] = w[i-16] + s0 + w[i-7] + s1;
    }
    uint32_t a = c->h[0], b = c->h[1], cc = c->h[2], d = c->h[3];
    uint32_t e = c->h[4], f = c->h[5], g = c->h[6], h = c->h[7];
    for (int i = 0; i < 64; i++) {
        uint32_t S1 = sha_rotr(e, 6) ^ sha_rotr(e, 11) ^ sha_rotr(e, 25);
        uint32_t ch = (e & f) ^ (~e & g);
        uint32_t t1 = h + S1 + ch + sha256_k[i] + w[i];
        uint32_t S0 = sha_rotr(a, 2) ^ sha_rotr(a, 13) ^ sha_rotr(a, 22);
        uint32_t maj = (a & b) ^ (a & cc) ^ (b & cc);
        uint32_t t2 = S0 + maj;
        h = g; g = f; f = e; e = d + t1;
        d = cc; cc = b; b = a; a = t1 + t2;
    }
    c->h[0] += a; c->h[1] += b; c->h[2] += cc; c->h[3] += d;
    c->h[4] += e; c->h[5] += f; c->h[6] += g; c->h[7] += h;
}

static void sha256_init(sha256_ctx_t *c)
{
    c->h[0] = 0x6a09e667u; c->h[1] = 0xbb67ae85u; c->h[2] = 0x3c6ef372u; c->h[3] = 0xa54ff53au;
    c->h[4] = 0x510e527fu; c->h[5] = 0x9b05688cu; c->h[6] = 0x1f83d9abu; c->h[7] = 0x5be0cd19u;
    c->len = 0; c->n = 0;
}

static void sha256_update(sha256_ctx_t *c, const uint8_t *p, size_t n)
{
    c->len += (uint64_t)n;
    while (n) {
        size_t take = 64 - c->n;
        if (take > n) take = n;
        memcpy(c->buf + c->n, p, take);
        c->n += take; p += take; n -= take;
        if (c->n == 64) { sha256_transform(c, c->buf); c->n = 0; }
    }
}

static void sha256_final_hex(sha256_ctx_t *c, char out[65])
{
    uint64_t bits = c->len * 8u;
    uint8_t pad[72];
    size_t padn = (c->n < 56) ? (56 - c->n) : (120 - c->n);
    memset(pad, 0, sizeof(pad));
    pad[0] = 0x80;
    sha256_update(c, pad, padn);
    uint8_t lenb[8];
    for (int i = 0; i < 8; i++) lenb[i] = (uint8_t)(bits >> (56 - i * 8));
    sha256_update(c, lenb, 8);
    static const char hex[] = "0123456789abcdef";
    for (int i = 0; i < 8; i++) {
        for (int j = 0; j < 4; j++) {
            uint8_t v = (uint8_t)(c->h[i] >> (24 - j * 8));
            out[i * 8 + j * 2] = hex[v >> 4];
            out[i * 8 + j * 2 + 1] = hex[v & 15];
        }
    }
    out[64] = 0;
}

static int h3_sha256_file(const char *path, char hex[65])
{
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    uint8_t *buf = (uint8_t *)malloc(H3_CHUNK);
    if (!buf) { close(fd); return -1; }
    sha256_ctx_t c;
    sha256_init(&c);
    int rc = -1;
    for (;;) {
        ssize_t r = read(fd, buf, H3_CHUNK);
        if (r < 0) { if (errno == EINTR) continue; break; }
        if (r == 0) { rc = 0; break; }
        sha256_update(&c, buf, (size_t)r);
    }
    free(buf);
    close(fd);
    if (rc == 0) sha256_final_hex(&c, hex);
    return rc;
}

static void json_put_escaped(const char *s)
{
    putchar('"');
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        switch (*p) {
        case '"': fputs("\\\"", stdout); break;
        case '\\': fputs("\\\\", stdout); break;
        case '\n': fputs("\\n", stdout); break;
        case '\r': fputs("\\r", stdout); break;
        case '\t': fputs("\\t", stdout); break;
        default:
            if (*p < 0x20) printf("\\u%04x", (unsigned)*p);
            else putchar(*p);
        }
    }
    putchar('"');
}

static int cmd_info_hug3_json(const char *path)
{
    h3_meta_t m;
    if (h3_open_meta(path, &m) < 0) return 1;
    if (h3_verify_blocks(&m, 0) < 0) { h3_meta_close(&m); return 1; }
    char sha[65];
    if (h3_sha256_file(path, sha) < 0) {
        fprintf(stderr, "hug3: cannot hash %s: %s\n", path, strerror(errno));
        h3_meta_close(&m); return 1;
    }
    const char *jm = (const char *)m.manifest;
    char desc[2200], minos[64];
    int has_desc = (json_find_string(jm, m.manifest_size, "description", desc, sizeof(desc)) == 0);
    int has_minos = (json_find_string(jm, m.manifest_size, "min_os_version", minos, sizeof(minos)) == 0);
    char arch0[32];
    snprintf(arch0, sizeof(arch0), "%s", m.mf.arch);
    char *comma = strchr(arch0, ',');
    if (comma) *comma = 0;

    printf("{\n");
    printf("  \"format\": \"hug3\",\n");
    printf("  \"app_id\": "); json_put_escaped(m.mf.app_id); printf(",\n");
    printf("  \"name\": "); json_put_escaped(m.mf.app_name); printf(",\n");
    printf("  \"version\": "); json_put_escaped(m.mf.version); printf(",\n");
    printf("  \"version_code\": %lu,\n", m.mf.version_code);
    printf("  \"arch\": "); json_put_escaped(arch0); printf(",\n");
    printf("  \"target_arch\": [");
    {
        const char *a = m.mf.arch;
        int first = 1;
        while (*a) {
            const char *e = strchr(a, ',');
            size_t n = e ? (size_t)(e - a) : strlen(a);
            char tmp[32];
            if (n < sizeof(tmp)) {
                memcpy(tmp, a, n); tmp[n] = 0;
                if (!first) printf(", ");
                json_put_escaped(tmp);
                first = 0;
            }
            if (!e) break;
            a = e + 1;
        }
    }
    printf("],\n");
    printf("  \"runtime\": "); json_put_escaped(m.mf.runtime); printf(",\n");
    printf("  \"session\": "); json_put_escaped(m.mf.session); printf(",\n");
    printf("  \"entry\": "); json_put_escaped(m.mf.entry); printf(",\n");
    if (m.mf.has_icon) {
        printf("  \"icon\": "); json_put_escaped(m.mf.icon); printf(",\n");
    }
    if (has_desc) {
        printf("  \"description\": "); json_put_escaped(desc); printf(",\n");
    }
    if (has_minos) {
        printf("  \"min_os_version\": "); json_put_escaped(minos); printf(",\n");
    }
    printf("  \"min_memory_mb\": %lu,\n", m.mf.min_memory_mb);
    if (m.mf.requires[0]) {
        printf("  \"requires\": [");
        const char *r = m.mf.requires;
        int first = 1;
        while (*r) {
            const char *e = strchr(r, ',');
            size_t n = e ? (size_t)(e - r) : strlen(r);
            char tmp[80];
            if (n < sizeof(tmp)) {
                memcpy(tmp, r, n); tmp[n] = 0;
                if (!first) printf(", ");
                json_put_escaped(tmp);
                first = 0;
            }
            if (!e) break;
            r = e + 1;
        }
        printf("],\n");
    }
    printf("  \"files\": %u,\n", m.file_count);
    printf("  \"blocks\": %u,\n", m.block_count);
    printf("  \"signature\": \"%s\",\n", (m.flags & 1u) ? "present-unverified" : "none");
    printf("  \"sha256\": \"%s\",\n", sha);
    printf("  \"size\": %llu\n", (unsigned long long)m.file_size);
    printf("}\n");
    h3_meta_close(&m);
    return 0;
}

static int file_is_hug3(const char *path)
{
    uint8_t m[4];
    int fd = open(path, O_RDONLY);
    if (fd < 0) return 0;
    ssize_t r = read(fd, m, 4);
    close(fd);
    return r == 4 && !memcmp(m, "HUG3", 4);
}