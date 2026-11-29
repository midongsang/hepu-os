# M5 字体并集替换与 12px A/B

日期：2026-11-29
范围：64 位桌面中文轮廓字体；32 位未改字体。

## 结论

M4 的 724 字 Unifont 轮廓换成 Droid Sans Fallback 的 779 码点并集后，当前 311 个 UI 汉字全部有轮廓字形，12px 可读、24/36px 无错形，输入法候选与提交回归通过。

- 字体数据：135,084 B → **119,612 B**（−15,472 B）
- 64 位内核：1,270,928 B → **1,255,440 B**（−15,488 B）
- 码点：724 → **779**（M4 的 724 字 ∪ 本轮 UI 字；Droid 自带 `霾`）
- 复合字形：**514 个全部展开为简单字形**
- 64 位构建：`0 error / 0 warning`
- 32 位内核：`3,905,325 B` 未变（字体只编入 64 位 `gfx64`）

## 为什么不是 M4 评估的 Noto 780 字子集

M4 的 `FONT_EVAL.md` 建议 Noto Sans CJK 780 字/140,504 B，但实际落地遇到两个硬限制：

1. Noto Sans CJK 源是 CFF 轮廓，内核 `ttf64.c` 只读 `glyf`。
2. Droid Sans Fallback 是 TrueType `glyf`，但 514 个汉字是 composite；`ttf64.c` 只走 `numberOfContours >= 0` 的简单字形，直接嵌入会让 24/36px 出现错形。

因此 M5 改用 Droid Sans Fallback，并在子集之间用 `DecomposingRecordingPen` 把 composite 全部展开，再二次子集裁掉未用组件。

## 生成与复现

```bash
python3 tools/gen_ui_cjk_font.py
```

脚本会读取当前 `cjk_font_data.c` 的 cmap、收集 `l10n64.c`/`hpdesk.c`/`hs_apps.c`/`gfx64.c` 的 UI 汉字，调用 `pyftsubset` 生成 Droid 子集、展开 composite、再子集并写回 C 数组。默认源：

```text
/usr/share/fonts/truetype/droid/DroidSansFallbackFull.ttf
```

可用 `HEPU_CJK_SRC` 指定其他同格式 TrueType 字体。本次源文件 SHA256：

```text
acb6440a713d880a13a21b468ba7cd43f5a2b2934972e51be791c880730777b8
```

脚本固定 `head.created/modified` 时间戳，同一源重复执行会得到相同 C 数组。

## A/B 证据

| 文件 | 内容 |
| --- | --- |
| `about-ab.png` | M4 724 字 vs M5 779 字，关于页四档样张并排 |
| `12px-ab.png` | 12px 正文 3× 最近邻放大对比 |
| `before-about.png` / `after-about.png` | 替换前后关于页原图 |
| `before-input.png` / `after-input.png` | 替换前后输入法页原图 |
| `after-system.png` | 系统信息页，含中文语言行与状态 |
| `after-desktop.png` | 中文日期桌面 |
| `after-drawer.png` | 抽屉中文应用名 |
| `ime-right-bar.png` / `ime-bottom-bar.png` | 字体替换后 IME 候选条右侧/底部钳制 |

12px 结论：新字体笔画更均匀，`关于赫普 OS`、`自主开发的 64 位操作系统` 在 3× 放大下清晰；旧 Unifont 轮廓偏单线、粗细微弱。24/36px 样张在新字体下无复合字形错位。

## 验证环境

- QEMU 1920×1080，RTC `2026-11-27 12:00`，无网卡，snapshot。
- 桌面取证：`tools/regress/l10n_m4_probe.sh`，17 张截图全部通过。
- IME 回归：`tools/regress/ime_m3_boundary_probe.sh`，输出 `PASS: bottom commit changed 4087 px`。
- 以上均为 QEMU 合成环境，不是真机验证。

## 已知边界

- 779 码点只保证当前 UI 文案；输入法 3,789 字候选仍由点阵兜底，二者字形风格不同。
- 32 位未替换字体，仍沿用 M4 前的 32 位字形路径。
- `霾` 已进入轮廓字库，但天气映射仍按 M4 的“轻雾”策略，不改变用户可见文案。
