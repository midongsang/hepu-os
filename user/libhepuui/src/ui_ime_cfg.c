/* ============================================================================
 * HepuOS S3b-5 — ring3 输入法配置（/data/ime.conf）
 * 桌面合成器（IME 模式/候选数/词频）与 Settings Input 页共用此文件后端。
 * 格式：mode=zh|en / candidates=5|7|9 / freq=on|off（缺省 en,9,on）。
 * ========================================================================== */
#include "ulib.h"
#include "hepu/desk.h"

#define IME_CFG_O_WRONLY 1
#define IME_CFG_O_CREAT  0x40
#define IME_CFG_O_TRUNC  0x200

static void cfg_defaults(int *mode, int *cand, int *freq)
{
    if (mode) *mode = 0;
    if (cand) *cand = 9;
    if (freq) *freq = 1;
}

int hui_ime_cfg_load(int *mode, int *cand, int *freq)
{
    int m = 0, c = 9, f = 1;
    char buf[128];
    int fd = open(HUI_IME_CFG_PATH, 0);
    if (fd < 0) {
        cfg_defaults(mode, cand, freq);
        return 0;
    }
    int n = read(fd, buf, (int)sizeof(buf) - 1);
    close(fd);
    if (n <= 0) {
        cfg_defaults(mode, cand, freq);
        return 0;
    }
    buf[n] = 0;
    int i = 0;
    while (i < n) {
        int j = i;
        while (j < n && buf[j] != '\n' && buf[j] != '\r') j++;
        int len = j - i;
        char *line = buf + i;
        if (len >= 5 && line[0] == 'm' && line[1] == 'o' && line[2] == 'd' &&
            line[3] == 'e' && line[4] == '=') {
            if (len >= 6 && line[5] == 'z' && line[6] == 'h') m = 1;
            else if (len >= 6 && line[5] == 'e') m = 0;
        } else if (len >= 11 && line[0] == 'c' && line[1] == 'a' && line[2] == 'n' &&
                   line[3] == 'd' && line[4] == 'i' && line[5] == 'd' &&
                   line[6] == 'a' && line[7] == 't' && line[8] == 'e' &&
                   line[9] == 's' && line[10] == '=') {
            if (len >= 12 && (line[11] == '5' || line[11] == '7' || line[11] == '9'))
                c = line[11] - '0';
        } else if (len >= 5 && line[0] == 'f' && line[1] == 'r' && line[2] == 'e' &&
                   line[3] == 'q' && line[4] == '=') {
            if (len >= 7 && line[5] == 'o' && line[6] == 'n') f = 1;
            else if (len >= 7 && line[5] == 'o' && line[6] == 'f' && len >= 8 && line[7] == 'f') f = 0;
            else if (len >= 7 && line[5] == 'o' && line[6] == 'f') f = 0;
            else if (len >= 6 && line[5] == '0') f = 0;
        }
        i = (j < n) ? j + 1 : n;
    }
    if (mode) *mode = m;
    if (cand) *cand = c;
    if (freq) *freq = f;
    return 1;
}

int hui_ime_cfg_save(int mode, int cand, int freq)
{
    char out[64];
    int p = 0;
    out[p++] = 'm'; out[p++] = 'o'; out[p++] = 'd'; out[p++] = 'e'; out[p++] = '=';
    if (mode) { out[p++] = 'z'; out[p++] = 'h'; }
    else { out[p++] = 'e'; out[p++] = 'n'; }
    out[p++] = '\n';
    out[p++] = 'c'; out[p++] = 'a'; out[p++] = 'n'; out[p++] = 'd'; out[p++] = 'i';
    out[p++] = 'd'; out[p++] = 'a'; out[p++] = 't'; out[p++] = 'e'; out[p++] = 's';
    out[p++] = '=';
    if (cand != 5 && cand != 7 && cand != 9) cand = 9;
    out[p++] = (char)('0' + cand);
    out[p++] = '\n';
    out[p++] = 'f'; out[p++] = 'r'; out[p++] = 'e'; out[p++] = 'q'; out[p++] = '=';
    if (freq) { out[p++] = 'o'; out[p++] = 'n'; }
    else { out[p++] = 'o'; out[p++] = 'f'; out[p++] = 'f'; }
    out[p++] = '\n';
    (void)syscall2(SYS_MKDIR, (uint64_t)(uintptr_t)"/data", 0755);
    (void)syscall1(SYS_UNLINK, (uint64_t)(uintptr_t)HUI_IME_CFG_PATH);
    int fd = open(HUI_IME_CFG_PATH, IME_CFG_O_WRONLY | IME_CFG_O_CREAT | IME_CFG_O_TRUNC);
    if (fd < 0) {
        printf("[IME-CFG] open FAIL rc=%d path=%s\n", fd, HUI_IME_CFG_PATH);
        return -1;
    }
    int n = write(fd, out, (size_t)p);
    close(fd);
    if (n != p) {
        printf("[IME-CFG] write %d/%d FAIL fd=%d\n", n, p, fd);
        return -1;
    }
    return 0;
}
