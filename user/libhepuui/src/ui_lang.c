/* ============================================================================
 * HepuOS libhepuui — S3b-4 系统语言状态与界面文案目录
 *
 * 语言唯一持久化位置为 rootfs 的 /lang.conf（内容 "en" 或 "zh\n"，OOBE 与
 * SYS_AUTH SET_LANG 写入）；/system.conf 的 lang= 行作为兼容回退。
 * 所有 GUI 进程通过同一份只读文件轮询，不依赖内核全局状态。
 * ========================================================================== */
#include "ulib.h"
#include "hepu/desk.h"

#define HUI_LANG_EN 0
#define HUI_LANG_ZH 1

static int g_hui_lang = -1;      /* -1=尚未读取 */
static int g_hui_lang_preview = -1;

static int hui_lang_parse_file(void)
{
    char buf[96];
    int fd = open("/lang.conf", 0);
    if (fd >= 0) {
        int n = read(fd, buf, (int)sizeof(buf) - 1);
        close(fd);
        if (n > 0) {
            buf[n] = 0;
            for (int i = 0; i < n && i < 8; i++) {
                if (buf[i] == ' ' || buf[i] == '\t' || buf[i] == '\n') continue;
                if (buf[i] == 'z') return HUI_LANG_ZH;
                if (buf[i] == 'e') return HUI_LANG_EN;
                break;
            }
        }
    }
    fd = open("/system.conf", 0);
    if (fd >= 0) {
        int n = read(fd, buf, (int)sizeof(buf) - 1);
        close(fd);
        if (n > 0) {
            buf[n] = 0;
            for (int i = 0; i + 5 < n; i++) {
                if (buf[i] == 'l' && buf[i+1] == 'a' && buf[i+2] == 'n' &&
                    buf[i+3] == 'g' && buf[i+4] == '=') {
                    if (buf[i+5] == 'z') return HUI_LANG_ZH;
                    if (buf[i+5] == 'e') return HUI_LANG_EN;
                }
            }
        }
    }
    return HUI_LANG_EN;
}

int hui_lang_is_zh(void)
{
    if (g_hui_lang_preview >= 0) return g_hui_lang_preview == HUI_LANG_ZH;
    if (g_hui_lang < 0) g_hui_lang = hui_lang_parse_file();
    return g_hui_lang == HUI_LANG_ZH;
}

int hui_lang_poll(void)
{
    int n = hui_lang_parse_file();
    if (g_hui_lang < 0) { g_hui_lang = n; return 0; }
    if (n == g_hui_lang) return 0;
    g_hui_lang = n;
    return 1;
}

void hui_lang_reload(void)
{
    g_hui_lang = hui_lang_parse_file();
}

void hui_lang_preview(int lang)
{
    g_hui_lang_preview = (lang < 0) ? -1 : (lang ? HUI_LANG_ZH : HUI_LANG_EN);
}

/* 文案目录：英文原文 -> 简体中文。由 ui_lang_catalog.h 生成，条目按英文排序。 */
#include "ui_lang_catalog.h"

const char *hui_tr(const char *en)
{
    if (!en || !en[0] || !hui_lang_is_zh()) return en;
    int lo = 0, hi = (int)(sizeof(g_hui_lang_catalog) / sizeof(g_hui_lang_catalog[0])) - 1;
    while (lo <= hi) {
        int mid = (lo + hi) >> 1;
        const char *a = g_hui_lang_catalog[mid].en;
        const char *b = en;
        while (*a && *a == *b) { a++; b++; }
        if (*a == *b) return g_hui_lang_catalog[mid].zh;
        if ((unsigned char)*a < (unsigned char)*b) lo = mid + 1;
        else hi = mid - 1;
    }
    return en;
}
