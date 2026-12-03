# OpenMono Nerd 字体资产

本目录保存 HepuOS 终端字体 `OpenMono Nerd` 的字体文件与许可证。

## 来源

- 上游项目: https://github.com/anomalyco/openmono
- 上游字体: OpenMono Nerd Regular
- 上游版本: `cef5e350b758c1118013e67a68dde0717c37c79d`（`dev/production`，2026-12-03 拉取）
- 设计: OpenMono 由 Anomaly 为 OpenCode 制作，基于 Iosevka；Nerd Fonts 图标由上游合并。

## 文件

| 文件 | 用途 | 大小 | SHA-256 |
| --- | --- | --- | --- |
| `OpenMonoNerd-Regular.ttf` | 完整字体，运行时从 `/fonts/OpenMonoNerd-Regular.ttf` 加载，覆盖完整 10,876 图标 | 3.24 MB | `1e0e5723710fd3d49590c9dce64ec25217df34a41d55c006a887cec87276a035` |
| `OpenMonoNerd-Terminal.ttf` | 历史候选子集（ASCII/Latin-1、制表符、Powerline、Devicons、Font Awesome 常用图标）；当前**不链入内核**，仅保留用于体积受限场景 | 632 KB | `6bc0242eb5f0f1c4b34e884e3c9c622384493045f04b399365f606a16feff9dd` |
| `OpenMonoNerd-OFL.txt` | 上游 SIL Open Font License 1.1 正本 | 4.4 KB | `1cd7104eb5b154ededc31554380a42d73aff422da1be1e726e3317581b6b4962` |
| `OpenMonoNerd-licenses/` | Nerd Fonts 图标来源的第三方许可证正本 | 120 KB | — |

## 许可

字体本体按 SIL Open Font License 1.1 发布。Nerd Fonts 图标来自多个第三方项目，
上游在 `fonts/OpenMonoNerd/licenses/` 保留了逐项许可证；本目录原样保存，分发时
必须与字体文件一同保留 `OpenMonoNerd-OFL.txt` 与 `OpenMonoNerd-licenses/`。

## 子集口径

`OpenMonoNerd-Terminal.ttf` 使用 fontTools `pyftsubset` 生成，保留：

- ASCII 与 Latin-1
- `U+2500-259F` 制表符/方块
- `U+E0A0-E0B7` Powerline
- `U+E300-E3FF` Devicons
- `U+E600-E8FF` Seti/codicons 常用段
- `U+F000-F2FF`、`U+F400-F4FF` Font Awesome 常用段

关键终端图标 `U+E0A0`（Git 分支）、`U+F07B`（文件夹）、`U+F15B`（文件）、
`U+F00C`（check）、`U+F071`（警告）均在子集内。实际启用的是运行时磁盘字体，
子集当前不参与启动流程。

## 启用

终端默认启用 OpenMono Nerd。两种显式配置方式（注册表优先）：

1. `/etc/terminal.conf`：

```ini
font-family = "OpenMono Nerd"
```

2. 注册表：

```sh
reg set font.terminal.family OpenMono Nerd
reg save
```

把值改成 `DejaVu Sans` 等非 OpenMono 名称即关闭 terminal face，终端回退 UI 字体。
字体文件必须位于 `/fonts/OpenMonoNerd-Regular.ttf`；打包脚本已随镜像写入。
