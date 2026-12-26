/* ============================================================================
 * HepuOS S3c-1 — ring3 显示外观配置（/data/k2_display.conf）
 * 桌面合成器与 Settings Display 页共用此文件后端。
 * 格式（定长，覆盖写不产生空窗）：
 *   shadow=0|1
 *   cursor=0|1          （0=Classic Xcursor，1=Modern 内置）
 *   screensaver=00|01|05|10 （分钟，00=关闭）
 * ========================================================================== */
#include "ulib.h"
#include "hepu/desk.h"

#define DISP_CFG_O_WRONLY 1
#define DISP_CFG_O_CREAT  0x40

static void display_cfg_defaults(hui_display_cfg_t *out)
{
    if (!out) return;
    out->shadow = 1;
    out->cursor_theme = 0;
    out->screensaver_min = 0;
}

int hui_display_cfg_equal(const hui_display_cfg_t *a, const hui_display_cfg_t *b)
{
    if (!a || !b) return 0;
    return a->shadow == b->shadow &&
           a->cursor_theme == b->cursor_theme &&
           a->screensaver_min == b->screensaver_min;
}

int hui_display_cfg_load(hui_display_cfg_t *out)
{
    hui_display_cfg_t c;
    display_cfg_defaults(&c);
    char buf[128];
    int fd = open(HUI_DISPLAY_CFG_PATH, 0);
    if (fd < 0) {
        if (out) *out = c;
        return 0;
    }
    int n = read(fd, buf, (int)sizeof(buf) - 1);
    close(fd);
    if (n <= 0) {
        if (out) *out = c;
        return 0;
    }
    buf[n] = 0;
    int i = 0;
    while (i < n) {
        int j = i;
        while (j < n && buf[j] != '\n' && buf[j] != '\r') j++;
        int len = j - i;
        const char *line = buf + i;
        if (len >= 8 && line[0] == 's' && line[1] == 'h' && line[2] == 'a' &&
            line[3] == 'd' && line[4] == 'o' && line[5] == 'w' &&
            line[6] == '=') {
            if (line[7] == '0' || line[7] == '1')
                c.shadow = line[7] - '0';
        } else if (len >= 8 && line[0] == 'c' && line[1] == 'u' && line[2] == 'r' &&
                   line[3] == 's' && line[4] == 'o' && line[5] == 'r' &&
                   line[6] == '=') {
            if (line[7] == '0' || line[7] == '1')
                c.cursor_theme = line[7] - '0';
        } else if (len >= 14 && line[0] == 's' && line[1] == 'c' && line[2] == 'r' &&
                   line[3] == 'e' && line[4] == 'e' && line[5] == 'n' &&
                   line[6] == 's' && line[7] == 'a' && line[8] == 'v' &&
                   line[9] == 'e' && line[10] == 'r' && line[11] == '=') {
            int v = 0, k = 12, digits = 0;
            while (k < len && line[k] >= '0' && line[k] <= '9' && digits < 2) {
                v = v * 10 + (line[k] - '0');
                k++;
                digits++;
            }
            if (digits > 0 && (v == 0 || v == 1 || v == 5 || v == 10))
                c.screensaver_min = v;
        }
        i = (j < n) ? j + 1 : n;
    }
    if (out) *out = c;
    return 1;
}

int hui_display_cfg_save(const hui_display_cfg_t *in)
{
    hui_display_cfg_t c;
    if (in) c = *in; else display_cfg_defaults(&c);
    if (c.shadow != 0 && c.shadow != 1) c.shadow = 1;
    if (c.cursor_theme != 0 && c.cursor_theme != 1) c.cursor_theme = 0;
    if (c.screensaver_min != 0 && c.screensaver_min != 1 &&
        c.screensaver_min != 5 && c.screensaver_min != 10)
        c.screensaver_min = 0;

    char out[64];
    int p = 0;
    out[p++] = 's'; out[p++] = 'h'; out[p++] = 'a'; out[p++] = 'd';
    out[p++] = 'o'; out[p++] = 'w'; out[p++] = '=';
    out[p++] = (char)('0' + c.shadow);
    out[p++] = '\n';
    out[p++] = 'c'; out[p++] = 'u'; out[p++] = 'r'; out[p++] = 's';
    out[p++] = 'o'; out[p++] = 'r'; out[p++] = '=';
    out[p++] = (char)('0' + c.cursor_theme);
    out[p++] = '\n';
    out[p++] = 's'; out[p++] = 'c'; out[p++] = 'r'; out[p++] = 'e';
    out[p++] = 'e'; out[p++] = 'n'; out[p++] = 's'; out[p++] = 'a';
    out[p++] = 'v'; out[p++] = 'e'; out[p++] = 'r'; out[p++] = '=';
    out[p++] = (char)('0' + (c.screensaver_min / 10));
    out[p++] = (char)('0' + (c.screensaver_min % 10));
    out[p++] = '\n';

    (void)syscall2(SYS_MKDIR, (uint64_t)(uintptr_t)"/data", 0755);
    /* 定长 33 字节覆盖写：不先 unlink，避免合成器轮询撞到空文件回落默认。 */
    int fd = open(HUI_DISPLAY_CFG_PATH, DISP_CFG_O_WRONLY | DISP_CFG_O_CREAT);
    if (fd < 0) {
        printf("[DISP-CFG] open FAIL rc=%d path=%s\n", fd, HUI_DISPLAY_CFG_PATH);
        return -1;
    }
    int n = write(fd, out, (size_t)p);
    close(fd);
    if (n != p) {
        printf("[DISP-CFG] write %d/%d FAIL fd=%d\n", n, p, fd);
        return -1;
    }
    return 0;
}