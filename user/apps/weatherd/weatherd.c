/* ============================================================================
 * HepuOS S3e-2: weatherd（非驻留联网天气 worker）
 *
 * 由 desk_shell 在网络链路 up 时按间隔 fork+exec 拉起，单次执行：
 *   1. SYS_WEATHER_FETCH(268) 让内核向固定天气源发 3 秒超时 HTTP GET；
 *   2. 从 JSON 解析常德当前温度/天气/湿度与今明两天高低温；
 *   3. 成功：原子写 /data/k2_weather（数据）并写 /data/k2_weather.state ok=1；
 *      失败：保留上次成功数据，只写 state ok=0 + reason，供桌面明确显示
 *      “服务不可达 / 数据过期”，不伪造天气；随后 exit(0)。
 *
 * 不做 while(1)、不后台常驻；失败下一次由桌面按重试间隔再次拉起。
 * ========================================================================== */
#include "../../ulib.h"
#include "hepu_weather.h"

#define WS_O_RDONLY 0
#define WS_O_WRONLY 1
#define WS_O_CREAT  0x40
#define WS_O_TRUNC  0x200
#define WS_PATH_DATA  "/data/k2_weather"
#define WS_PATH_STATE "/data/k2_weather.state"
#define WS_BODY_MAX   HEPU_WEATHER_BODY_MAX

static uint8_t g_body[WS_BODY_MAX + 1];
static char g_small[512];

static void out(const char *s) { while (*s) write(STDOUT_FILENO, s++, 1); }
static void out_dec(uint32_t v)
{
    char b[12]; int i = 0;
    if (v == 0) { write(STDOUT_FILENO, "0", 1); return; }
    while (v && i < 12) { b[i++] = (char)('0' + v % 10); v /= 10; }
    while (i > 0) write(STDOUT_FILENO, &b[--i], 1);
}
static void out_int(int v)
{
    if (v < 0) { write(STDOUT_FILENO, "-", 1); out_dec((uint32_t)(-v)); }
    else out_dec((uint32_t)v);
}
static int s_append(char *d, int cap, int p, const char *s)
{
    while (*s && p < cap - 1) d[p++] = *s++;
    d[p] = 0;
    return p;
}
static int s_dec(char *d, int cap, int p, long v)
{
    char b[16]; int n = 0; int neg = v < 0;
    unsigned long u = neg ? (unsigned long)(-v) : (unsigned long)v;
    if (neg && p < cap - 1) d[p++] = '-';
    if (u == 0) b[n++] = '0';
    while (u && n < 15) { b[n++] = (char)('0' + u % 10); u /= 10; }
    while (n > 0 && p < cap - 1) d[p++] = b[--n];
    d[p] = 0;
    return p;
}

/* ---- 最小文件 IO（与 logd 同模式：整写 + fsync + rename 原子替换） ---- */
static int ws_mkdir(const char *p) { return (int)syscall2(SYS_MKDIR, (uint64_t)p, 0); }
static int path_exists(const char *path)
{
    int fd = open(path, WS_O_RDONLY);
    if (fd < 0) return 0;
    close(fd);
    return 1;
}
static int write_whole(const char *path, const char *buf, int len)
{
    int fd = open(path, WS_O_WRONLY | WS_O_CREAT | WS_O_TRUNC);
    if (fd < 0) return -1;
    int off = 0;
    while (off < len) {
        int w = write(fd, buf + off, (size_t)(len - off));
        if (w <= 0) { close(fd); return -1; }
        off += w;
    }
    if ((int)syscall1(SYS_FSYNC, (uint64_t)fd) != 0) { close(fd); return -1; }
    close(fd);
    return len;
}
static int write_atomic(const char *path, const char *buf, int len)
{
    char tmp[72], old[72];
    int p = s_append(tmp, (int)sizeof(tmp), 0, path); s_append(tmp, (int)sizeof(tmp), p, ".tmp");
    p = s_append(old, (int)sizeof(old), 0, path); s_append(old, (int)sizeof(old), p, ".old");
    if (path_exists(tmp)) syscall1(SYS_UNLINK, (uint64_t)tmp);
    if (write_whole(tmp, buf, len) < 0) {
        if (path_exists(tmp)) syscall1(SYS_UNLINK, (uint64_t)tmp);
        return -1;
    }
    if (path_exists(path)) {
        if (path_exists(old)) syscall1(SYS_UNLINK, (uint64_t)old);
        if ((int)syscall2(SYS_RENAME, (uint64_t)path, (uint64_t)old) != 0) {
            syscall1(SYS_UNLINK, (uint64_t)tmp);
            return -1;
        }
    }
    if ((int)syscall2(SYS_RENAME, (uint64_t)tmp, (uint64_t)path) != 0) {
        if (path_exists(old)) syscall2(SYS_RENAME, (uint64_t)old, (uint64_t)path);
        syscall1(SYS_UNLINK, (uint64_t)tmp);
        return -1;
    }
    if (path_exists(old)) syscall1(SYS_UNLINK, (uint64_t)old);
    return len;
}

/* ---- JSON 扫描（只针对固定天气源字段，不做通用解析器） ---- */
static int body_has(const char *needle)
{
    int nl = 0; while (needle[nl]) nl++;
    int blen = 0; while (blen < (int)WS_BODY_MAX && g_body[blen]) blen++;
    for (int i = 0; i + nl <= blen; i++) {
        int j = 0; while (j < nl && g_body[i + j] == (uint8_t)needle[j]) j++;
        if (j == nl) return 1;
    }
    return 0;
}
/* 找第 occ 个 "key":"value" 里的 value 起点；返回结束引号位置，失败 -1。 */
static int find_str_occ(const char *key, int occ, int *vstart, int *vlen)
{
    int kl = 0; while (key[kl]) kl++;
    int blen = 0; while (blen < (int)WS_BODY_MAX && g_body[blen]) blen++;
    int seen = 0;
    for (int i = 0; i + kl + 3 <= blen; i++) {
        int j = 0;
        if (g_body[i] != '"') continue;
        while (j < kl && g_body[i + 1 + j] == (uint8_t)key[j]) j++;
        if (j != kl) continue;
        int k = i + 1 + kl;
        if (k >= blen || g_body[k] != '"') continue;
        k++;
        if (k >= blen || g_body[k] != ':') continue;
        k++;
        while (k < blen && (g_body[k] == ' ' || g_body[k] == '\t')) k++;
        if (k >= blen || g_body[k] != '"') continue;
        k++;
        int s = k;
        while (k < blen && g_body[k] != '"') {
            if (g_body[k] == '\\' && k + 1 < blen) k++;
            k++;
        }
        if (k >= blen) return -1;
        if (seen == occ) { *vstart = s; *vlen = k - s; return 0; }
        seen++;
        i = k;
    }
    return -1;
}
/* 复制为 UTF-8 安全单行字段：丢弃控制字符，按码点边界截断，禁止换行破坏落盘格式。 */
static void copy_field(int vs, int vl, char *dst, int cap)
{
    int di = 0;
    for (int i = 0; i < vl && di < cap - 5; ) {
        unsigned char c = g_body[vs + i];
        if (c == '\\' && i + 1 < vl) {
            unsigned char n = g_body[vs + i + 1];
            if (n == '"' || n == '\\' || n == '/') { dst[di++] = (char)n; i += 2; continue; }
            i += 2; continue;
        }
        int need = 1;
        if (c >= 0xF0) need = 4; else if (c >= 0xE0) need = 3; else if (c >= 0xC0) need = 2;
        if (c < 0x20) { i++; continue; }
        if (i + need > vl) break;
        int okseq = 1;
        for (int q = 1; q < need; q++) {
            unsigned char cc = g_body[vs + i + q];
            if ((cc & 0xC0) != 0x80) { okseq = 0; break; }
        }
        if (!okseq) { i++; continue; }
        if (di + need > cap - 5) break;
        for (int q = 0; q < need; q++) dst[di++] = (char)g_body[vs + i + q];
        i += need;
    }
    dst[di] = 0;
}
static int get_field(const char *key, int occ, char *dst, int cap)
{
    int vs = -1, vl = 0;
    if (find_str_occ(key, occ, &vs, &vl) != 0) { dst[0] = 0; return 0; }
    copy_field(vs, vl, dst, cap);
    return dst[0] != 0;
}
/* 从 "高温 12℃" / "-3℃" 抽第一个整数（可负），输出十进制字符串。 */
static int get_num_field(const char *key, int occ, char *dst, int cap)
{
    char tmp[48]; int vs = -1, vl = 0;
    if (find_str_occ(key, occ, &vs, &vl) != 0) { dst[0] = 0; return 0; }
    copy_field(vs, vl, tmp, sizeof(tmp));
    int i = 0;
    while (tmp[i] && !(tmp[i] >= '0' && tmp[i] <= '9')) i++;
    if (!tmp[i]) { dst[0] = 0; return 0; }
    char *p = tmp + i;
    char *end = p;
    while (*end && *end >= '0' && *end <= '9') end++;
    *end = 0;
    int o = 0;
    if (i > 0 && tmp[i - 1] == '-') dst[o++] = '-';
    for (char *q = p; *q && o < cap - 1; q++) dst[o++] = *q;
    dst[o] = 0;
    return 1;
}

static int write_state(int ok, uint32_t attempt, const char *reason)
{
    int p = 0;
    p = s_append(g_small, (int)sizeof(g_small), p, "ver=1\nok=");
    p = s_append(g_small, (int)sizeof(g_small), p, ok ? "1" : "0");
    p = s_append(g_small, (int)sizeof(g_small), p, "\nattempt=");
    p = s_dec(g_small, (int)sizeof(g_small), p, (long)attempt);
    p = s_append(g_small, (int)sizeof(g_small), p, "\nreason=");
    p = s_append(g_small, (int)sizeof(g_small), p, reason ? reason : "unknown");
    p = s_append(g_small, (int)sizeof(g_small), p, "\nend=1\n");
    return write_atomic(WS_PATH_STATE, g_small, p) > 0 ? 0 : -1;
}

static int parse_and_store(uint32_t now, char *why, int whycap)
{
    char city[64], temp[24], desc[64], shidu[24];
    char tlo[16], thi[16], ttype[64], mlo[16], mhi[16], mtype[64];
    if (!body_has("\"status\":200")) { s_append(why, whycap, 0, "bad_json"); return -1; }
    if (!get_field("city", 0, city, (int)sizeof(city)) ||
        !get_field("wendu", 0, temp, (int)sizeof(temp)) ||
        !get_field("shidu", 0, shidu, (int)sizeof(shidu))) {
        s_append(why, whycap, 0, "missing_current"); return -1;
    }
    if (!get_field("type", 0, desc, (int)sizeof(desc)) ||
        !get_num_field("low", 0, tlo, (int)sizeof(tlo)) ||
        !get_num_field("high", 0, thi, (int)sizeof(thi)) ||
        !get_num_field("low", 1, mlo, (int)sizeof(mlo)) ||
        !get_num_field("high", 1, mhi, (int)sizeof(mhi)) ||
        !get_field("type", 1, mtype, (int)sizeof(mtype))) {
        s_append(why, whycap, 0, "missing_forecast"); return -1;
    }
    s_append(ttype, (int)sizeof(ttype), 0, desc);

    int p = 0;
    p = s_append(g_small, (int)sizeof(g_small), p, "ver=1\nok=1\n");
    p = s_append(g_small, (int)sizeof(g_small), p, "city="); p = s_append(g_small, (int)sizeof(g_small), p, city);
    p = s_append(g_small, (int)sizeof(g_small), p, "\ntemp="); p = s_append(g_small, (int)sizeof(g_small), p, temp);
    p = s_append(g_small, (int)sizeof(g_small), p, "\ndesc="); p = s_append(g_small, (int)sizeof(g_small), p, desc);
    p = s_append(g_small, (int)sizeof(g_small), p, "\nshidu="); p = s_append(g_small, (int)sizeof(g_small), p, shidu);
    p = s_append(g_small, (int)sizeof(g_small), p, "\ntoday_lo="); p = s_append(g_small, (int)sizeof(g_small), p, tlo);
    p = s_append(g_small, (int)sizeof(g_small), p, "\ntoday_hi="); p = s_append(g_small, (int)sizeof(g_small), p, thi);
    p = s_append(g_small, (int)sizeof(g_small), p, "\ntoday_type="); p = s_append(g_small, (int)sizeof(g_small), p, ttype);
    p = s_append(g_small, (int)sizeof(g_small), p, "\ntmr_lo="); p = s_append(g_small, (int)sizeof(g_small), p, mlo);
    p = s_append(g_small, (int)sizeof(g_small), p, "\ntmr_hi="); p = s_append(g_small, (int)sizeof(g_small), p, mhi);
    p = s_append(g_small, (int)sizeof(g_small), p, "\ntmr_type="); p = s_append(g_small, (int)sizeof(g_small), p, mtype);
    p = s_append(g_small, (int)sizeof(g_small), p, "\nfetched="); p = s_dec(g_small, (int)sizeof(g_small), p, (long)now);
    p = s_append(g_small, (int)sizeof(g_small), p, "\nend=1\n");
    if (write_atomic(WS_PATH_DATA, g_small, p) <= 0) {
        s_append(why, whycap, 0, "write_failed"); return -1;
    }
    out("[WEATHERD] ok city="); out(city); out(" temp="); out(temp);
    out(" desc="); out(desc); out(" today="); out(tlo); out("~"); out(thi);
    out(" tomorrow="); out(mlo); out("~"); out(mhi); out("\n");
    return 0;
}

int main(void)
{
    ws_mkdir("/data");
    uint32_t now = (uint32_t)time();
    char why[24]; why[0] = 0;
    int r = (int)syscall3(SYS_WEATHER_FETCH, (uint64_t)(uintptr_t)g_body,
                          (uint64_t)WS_BODY_MAX, 3);
    out("[WEATHERD] fetch rc="); out_int(r); out("\n");
    if (r <= 0) {
        const char *reason = "http_failed";
        if (r == -2) reason = "no_ip";
        else if (r == -4) reason = "http_status";
        else if (r == -5) reason = "empty_body";
        write_state(0, now ? now : (uint32_t)time(), reason);
        out("[WEATHERD] failed reason="); out(reason); out("\n");
        return 1;
    }
    g_body[r < (int)WS_BODY_MAX ? r : (int)WS_BODY_MAX] = 0;
    if (parse_and_store(now ? now : (uint32_t)time(), why, (int)sizeof(why)) != 0) {
        write_state(0, now ? now : (uint32_t)time(), why[0] ? why : "parse_failed");
        out("[WEATHERD] failed reason="); out(why[0] ? why : "parse_failed"); out("\n");
        return 1;
    }
    write_state(1, now ? now : (uint32_t)time(), "ok");
    return 0;
}

void _start(void) { exit(main()); }
