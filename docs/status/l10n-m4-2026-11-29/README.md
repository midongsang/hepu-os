# M4 桌面主要可见文案中文化

日期：2026-11-29
范围：64 位桌面；32 位仅做编译与启动冒烟。

## 结论

- Settings 的 System 页语言行已可点击，**同一窗口内切到中文后立即重绘**，不重启。
- Settings 八个页面（外观、面板、系统、关于、显示、账户、电池、输入）主要文案均为中文。
- 桌面日期改为“11月27日 星期五”；应用显示名为中文，内部 `strcmp` 仍用英文内部名。
- 抽屉、启动器、标题栏、Dock、Alt+Tab、占位页均走显示名映射。
- 控制中心“快速 / 设备 / 音频”三页、电源菜单、桌面右键菜单均为中文。
- 天气卡、抽屉天气页、无网络占位为中文；天气现象按中文映射，`霾` 输出“轻雾”。
- About 页提供 12/16/24/36px 四档“赫普操作系统”字体样张。

## 关键修复：语言行点不到

旧实现把语言/驱动/通知/存储/注册表等行判定嵌在“点击左侧 System 导航项”的分支里，导航项与内容行的 y 不可能同时命中，所以语言行实际不可点。并且命中公式把内容起始偏移算少了 30px。

本轮将语言行判定移到导航命中之前，按真实绘制基线 `w->y + 228`（100% 缩放）计算：

```c
int lang_y = w->y + hs_set_k(w,36) + hs_set_k(w,30)
           + 6*hs_set_k(w,24) + hs_set_k(w,10) + hs_set_k(w,8);
if (x >= content_x && y >= lang_y && y <= lang_y + hs_set_k(w,24)) {
    l10n64_set_lang(nl);
    reg64_set("sys.lang", nl ? "en" : "zh");
    reg64_save();
    g_content_dirty = 1;
}
```

QEMU 串口证据：`[SETTINGS] language switched (independent row hit)`；切换后继续导航到页面 `0x0/0x1/0x4/0x5/0x6/0x7/0x3` 并截图。

## 天气映射

输入描述按最长/优先规则匹配，输出中文：

`晴 / 晴间多云 / 多云 / 阴 / 雷阵雨 / 雨夹雪 / 大雨 / 中雨 / 小雨 / 阵雨 / 冰雹 / 大雪 / 中雪 / 小雪 / 雾 / 轻雾 / 沙尘 / 大风`

`霾` 映射为 `轻雾`，因为 `霾` 在内嵌 TTF 与 16px 点阵中都没有字形；不能直接上屏。

## 构建

| 项 | 结果 |
| --- | --- |
| 64 位 `make -C kernel/arch/x86_64 -j2` | 退出 0，`error:` 0 |
| 64 位产物 | `build_x86_64/hepu-kernel64.bin` 1,270,928 B |
| 32 位 `make -j2` | 退出 0，`error:` 0 |
| 32 位产物 | `build_v250/hepu-kernel.bin` 3,905,325 B |
| 双内核镜像 | `/tmp/hepu-m4-ev/build/hepu.img` 268,435,456 B |

## 取证环境

QEMU 1920×1080，RTC 固定 2026-11-27 12:00，`-nic none`，snapshot 盘，USB tablet。脚本 `tools/regress/l10n_m4_probe.sh`，一键重建镜像后运行。

## 截图索引

| 文件 | 内容 |
| --- | --- |
| `01-system-en.png` | 切换前 Settings System 英文 |
| `02-system-zh-inplace.png` | 点语言行后同窗口中文 |
| `03-appearance-zh.png` | 外观（壁纸 1、填充/适应/拉伸/平铺/居中） |
| `04-panels-zh.png` | 面板七项 |
| `05-display-zh.png` | 显示 |
| `06-accounts-zh.png` | 账户 |
| `07-battery-zh.png` | 电池 |
| `08-input-zh.png` | 输入法 |
| `09-about-font-zh.png` | 关于与四档字体样张 |
| `10-desktop-zh.png` | 中文日期桌面 |
| `11-drawer-zh.png` | 抽屉中文应用名 |
| `12-control-quick-zh.png` | 控制中心快速页 |
| `13-control-devices-zh.png` | 控制中心设备页 |
| `14-control-audio-zh.png` | 控制中心音频页（手电） |
| `15-power-menu-zh.png` | 电源菜单 |
| `16-context-menu-zh.png` | 桌面右键菜单 |
| `32-lock.png` | 32 位启动冒烟（未做中文化） |
| `font-outline-host-sample.png` | 主机侧 Noto 轮廓子集样张，仅作评估参考 |
