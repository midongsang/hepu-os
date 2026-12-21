/* ============================================================================
 * 赫普OS 64位 - 多语言框架 (l10n)
 * V0.13.23: P1 底层 — 系统多语言与语言切换
 *
 * 字符串表: 双语言 (zh_CN 中文 / en_US 英文), ID 查询
 * 语言设置: 持久化到系统注册表 sys.lang (zh|en)
 * ========================================================================== */

#include <stdint.h>
#include <stddef.h>
#include "l10n64.h"

extern const char *reg64_get(const char *key, const char *def);
extern int reg64_set(const char *key, const char *value);
extern int reg64_save(void);
extern void vga_puts(const char *s);

/* 语言 ID */
enum { HEPU_LANG_ZH = 0, HEPU_LANG_EN = 1 };

static int g_lang = HEPU_LANG_EN;

/* 字符串表: [语言][ID] */
static const char *g_str[2][L10N_STR_COUNT] = {
    /* zh_CN */
    {
        "\xe6\xac\xa2\xe8\xbf\x8e\xe4\xbd\xbf\xe7\x94\xa8 Hepu OS",              /* 欢迎使用 Hepu OS */
        "\xe8\xaf\xb7\xe8\xbe\x93\xe5\x85\xa5\xe5\xaf\x86\xe7\xa0\x81",          /* 请输入密码 */
        "\xe7\x82\xb9\xe5\x87\xbb\xe7\x99\xbb\xe5\xbd\x95",                      /* 点击登录 */
        "\xe5\x85\xb3\xe6\x9c\xba",                                              /* 关机 */
        "\xe7\xbd\x91\xe7\xbb\x9c",                                              /* 网络 */
        "\xe9\x9f\xb3\xe9\x87\x8f",                                              /* 音量 */
        "\xe7\x94\xb5\xe6\xb1\xa0",                                              /* 电池 */
        "\xe7\xb3\xbb\xe7\xbb\x9f\xe8\xae\xbe\xe7\xbd\xae",                      /* 系统设置 */
        "\xe8\xaf\xad\xe8\xa8\x80",                                              /* 语言 */
        "\xe5\xbd\x93\xe5\x89\x8d\xe8\xaf\xad\xe8\xa8\x80",                      /* 当前语言 */
        "\xe5\x88\x87\xe6\x8d\xa2\xe8\xaf\xad\xe8\xa8\x80",                      /* 切换语言 */
        "\xe8\xa7\xa3\xe9\x94\x81",                                              /* 解锁 */
        "ESC \xe9\x94\x81\xe5\xb1\x8f",                                          /* ESC 锁屏 */
        "%02d:%02d %04d-%02d-%02d",                                              /* 时钟格式 */
        "\xe5\xaf\x86\xe7\xa0\x81\xe9\x94\x99\xe8\xaf\xaf\xef\xbc\x8c\xe8\xaf\xb7\xe9\x87\x8d\xe6\x96\xb0\xe8\xbe\x93\xe5\x85\xa5", /* 密码错误，请重新输入 */
        "\xe9\x94\xae\xe7\x9b\x98",                                              /* 键盘 */
        "\xe7\x82\xb9\xe5\x87\xbb\xe8\xbf\x9b\xe5\x85\xa5\xe6\xa1\x8c\xe9\x9d\xa2", /* 点击进入桌面 */
    },
    /* en_US */
    {
        "Welcome to Hepu OS",
        "Enter password",
        "Click to sign in",
        "Shut down",
        "Network",
        "Volume",
        "Battery",
        "System Settings",
        "Language",
        "Current language",
        "Switch language",
        "Unlock",
        "ESC to lock",
        "%02d:%02d %04d-%02d-%02d",
        "Wrong password, please try again",
        "VKB",
        "Click to enter desktop",
    }
};

/* M4: 桌面 UI 文案表。顺序必须与 l10n64.h 的 L10N_UI_* 枚举完全一致。 */
static const struct {
    const char *zh;
    const char *en;
} g_ui[] = {
    {"终端", "Terminal"},
    {"文件", "Files"},
    {"浏览器", "Browser"},
    {"设置", "Settings"},
    {"编辑器", "Editor"},
    {"计算器", "Calculator"},
    {"备忘录", "Notes"},
    {"任务管理", "Task Manager"},
    {"应用商店", "App Store"},
    {"关于", "About"},
    {"设备管理", "Device Manager"},
    {"磁盘管理", "Disk Manager"},
    {"日志查看", "Log Viewer"},

    {"外观", "Appearance"},
    {"面板", "Panels"},
    {"系统", "System"},
    {"关于", "About"},
    {"显示", "Display"},
    {"账户", "Accounts"},
    {"电池", "Battery"},
    {"输入", "Input"},

    {"外观", "Appearance"},
    {"面板", "Panels"},
    {"系统信息", "System Information"},
    {"输入法", "Input Method"},
    {"账户", "Accounts"},
    {"显示", "Display"},
    {"关于赫普 OS", "About Hepu OS"},

    {"主题：深色", "Theme: Dark"},
    {"主题：浅色", "Theme: Light"},
    {"强调色（点击应用）：", "Accent Color (click to apply):"},
    {"字体：DejaVu Sans", "Font: DejaVu Sans"},
    {"时钟字号：", "Clock Size: "},
    {"壁纸：", "Wallpaper:"},
    {"布局：", "Layout:"},
    {"桌面：", "Desktop:"},
    {"界面缩放 ", "UI scale "},
    {"字体样张", "Font specimen"},

    {"顶栏", "Top Bar"},
    {"灵动岛", "Dynamic Island"},
    {"程序坞", "Dock"},
    {"时钟", "Clock"},
    {"天气", "Weather"},
    {"侧栏", "Sidebar"},
    {"控制中心", "Control Center"},

    {"系统：", "OS:"},
    {"内核：", "Kernel:"},
    {"处理器：", "CPU:"},
    {"内存：", "Memory:"},
    {"图形：", "Graphics:"},
    {"文件系统：", "Filesystem:"},
    {"语言：", "Language: "},
    {"[切换]", "[switch]"},
    {"驱动：", "Drivers: "},

    {"模式：", "Mode: "},
    {"中文（ZH）", "Chinese (ZH)"},
    {"英文（EN）", "English (EN)"},
    {"每页候选：", "Candidates/page: "},
    {"  [点击 5/7/9]", "  [Click 5/7/9]"},
    {"记住词频：", "Remember frequency: "},
    {"切换键：Ctrl+Space", "Switch key: Ctrl+Space"},
    {"词组优先于单字。", "Words rank before single chars."},
    {"开", "On"},
    {"关", "Off"},

    {"快速", "Quick"},
    {"设备", "Devices"},
    {"音频", "Audio"},
    {"快速控制", "Quick Controls"},
    {"音频与显示", "Audio & Display"},
    {"音量", "Volume"},
    {"亮度", "Brightness"},
    {"无线", "WiFi"},
    {"蓝牙", "BT"},
    {"飞行", "Air"},
    {"勿扰", "DND"},
    {"定位", "Loc"},
    {"手电", "Torch"},
    {"以太网", "Ethernet"},
    {"音频", "Audio"},
    {"背光", "Backlight"},
    {"就绪", "Ready"},
    {"无适配器", "No adapter"},
    {"无驱动", "No driver"},
    {"无无线适配器", "No WiFi adapter"},
    {"无蓝牙适配器", "No Bluetooth adapter"},
    {"无 AC'97 设备", "No AC'97 device"},
    {"无背光驱动", "No backlight driver"},
    {"无射频后端", "No radio backend"},
    {"无定位服务", "No location provider"},
    {"无手电设备", "No torch device"},

    {"注销", "Log out"},
    {"重启", "Reboot"},

    {"关闭窗口", "Close window"},
    {"取消", "Cancel"},
    {"刷新桌面", "Refresh desktop"},
    {"打开文件", "Open Files"},
    {"显示设置", "Display settings"},
    {"任务管理器", "Task manager"},

    {"天气", "Weather"},
    {"无网络", "No network"},
    {"常德", "Changde"},
    {"当前天气", "Current conditions"},
    {"暂无实况", "No current reading"},
    {"天气服务不可用。", "Weather service unavailable."},
    {"请检查网络后重试。", "Check network and retry."},
    {"来源：t.weather.itboy.net", "Source: t.weather.itboy.net"},
    {"晴", "Clear"},
    {"晴间多云", "Partly cloudy"},
    {"多云", "Cloudy"},
    {"阴", "Overcast"},
    {"雷阵雨", "Thunderstorm"},
    {"雨夹雪", "Sleet"},
    {"大雨", "Heavy rain"},
    {"中雨", "Rain"},
    {"小雨", "Light rain"},
    {"阵雨", "Showers"},
    {"冰雹", "Hail"},
    {"大雪", "Heavy snow"},
    {"中雪", "Snow"},
    {"小雪", "Light snow"},
    {"雾", "Fog"},
    {"轻雾", "Haze"},
    {"沙尘", "Dust"},
    {"大风", "Windy"},
    {"应用", "Apps"},
    {"天气", "Weather"},
    {"应用", "Applications"},
};

typedef char l10n_ui_table_count_check[
    (sizeof(g_ui) / sizeof(g_ui[0]) == L10N_UI_COUNT) ? 1 : -1];

/* 初始化: 从注册表读语言 */
int l10n64_init(void)
{
    const char *v = reg64_get("sys.lang", 0);
    if (v && v[0] == 'z' && v[1] == 'h' && !v[2]) {
        g_lang = HEPU_LANG_ZH;
    } else {
        g_lang = HEPU_LANG_EN;
    }
    vga_puts("[L10N] language: ");
    vga_puts(g_lang == HEPU_LANG_EN ? "en_US" : "zh_CN");
    vga_puts("\n");
    return 0;
}

/* 当前语言: 0=zh, 1=en */
int l10n64_get_lang(void)
{
    return g_lang;
}

/* 切换语言并持久化 */
int l10n64_set_lang(int lang)
{
    if (lang != HEPU_LANG_ZH && lang != HEPU_LANG_EN) return -1;
    g_lang = lang;
    reg64_set("sys.lang", lang == HEPU_LANG_EN ? "en" : "zh");
    reg64_save();
    return 0;
}

/* 语言名(展示用): "zh_CN" / "en_US" */
const char *l10n64_lang_name(void)
{
    return g_lang == HEPU_LANG_EN ? "en_US" : "zh_CN";
}

/* 查询翻译字符串 */
const char *l10n64_tr(int id)
{
    if (id < 0 || id >= L10N_STR_COUNT) return "";
    return g_str[g_lang][id];
}

/* M4: 查询桌面 UI 文案 */
const char *l10n64_ui(int id)
{
    if (id < 0 || id >= L10N_UI_COUNT) return "";
    return g_lang == HEPU_LANG_EN ? g_ui[id].en : g_ui[id].zh;
}
