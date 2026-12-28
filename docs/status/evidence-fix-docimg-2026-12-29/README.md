---
title: "修复证据：OPEN-HYG-DOCIMG-01 18 个 WebP 假 PNG 转真 PNG 并纳入文档门禁（2026-12-29）"
status: active
sys_version: 0.69.1
updated: 2026-12-29
owner: status
source_of_truth: docs/assets/cursors/c0.png..c16.png, docs/status/evidence-hbuild-android-arm64-2026-12-25/real-device-helloandroid-success.png, tools/check_docs.py
---

# 修复证据：`OPEN-HYG-DOCIMG-01`（P3，18 个 `.png` 实为 WebP）

## 1. 问题与根因

- `docs/assets/cursors/c0.png`…`c16.png` 共 17 个光标源图与 `docs/status/evidence-hbuild-android-arm64-2026-12-25/real-device-helloandroid-success.png` 的扩展名为 `.png`，实际文件头为 `RIFF…WEBP`。
- 根因是历史素材/截图转换时按 WebP 编码但沿用 `.png` 命名；`tools/gen_modern_cursor.py` 用 PIL 按内容嗅探打开因此未报错，文档门禁此前也未校验 PNG 魔数。
- 在干净 `git archive HEAD` 副本上应用新门禁复现：`tools/check_docs.py` 精确报 18 条 `[PNG-MAGIC]` 错误（`warns=0 errors=18`），见 `check-docs-prefix.txt`。其余 1600 个 `.png` 无异常。

## 2. 修复内容

- 用 Pillow 10.4.0 将 18 个文件按原尺寸/原通道重新编码为真正 PNG（`\x89PNG\r\n\x1a\n`）：17 个光标图保持 RGBA 128×128，真实设备截图保持 RGB 1080×2400；保存前后逐像素比对完全一致，文件体积从 WebP 的 2.6–138.7 KB 变为 PNG 的 3.4–390.9 KB（均远低于 5 MB 门禁上限）。
- 未改文件名和任何引用（`docs/assets/cursors`、截图引用继续可用）；未触碰未提交 WIP 的 `tools/gen_modern_cursor.py`；PIL 仍可按内容读取新 PNG。
- `tools/check_docs.py` 新增规则 8：遍历 `docs/**/*.png` 读取前 8 字节，必须是 PNG 签名，否则报 `[PNG-MAGIC]` 阻断；同步更新脚本顶部规则说明。
- 修复后工作区全量扫描：`docs` 下 1,618 个 `.png`，`bad=0`，见 `asset-inventory.txt`。

## 3. 验证

- 未修复对照：`git archive HEAD` 到 `/tmp/hepu-docimg-prefix` 并复制新 `tools/check_docs.py` 运行，`rc=1`、`warns=0 errors=18`（17 个 cursor + 1 个截图），见 `check-docs-prefix.txt`。
- 修复后：仓库 `python3 tools/check_docs.py` `rc=0`、`warns=0 errors=0`，见 `check-docs-fix.txt`；`python3 tools/gen_docs_index.py --check` `rc=0`。
- 逐文件像素等价检查：PIL `Image.open` 解码前后 mode/size/像素列表完全一致；18 个文件头均为 `89504e470d0a1a0a`，尺寸/大小/md5 见 `asset-inventory.txt`。
- 本项是文档资产与文档门禁修复，未改内核/用户态/启动镜像源码，因此未重建内核/镜像、未运行 QEMU；运行时产品路径不受影响。

## 4. 证据文件

- `asset-inventory.txt`：修复后全量 1,618 个 `.png` 扫描结果与 18 个转换文件的尺寸/字节数/签名/md5。
- `check-docs-prefix.txt` / `check-docs-fix.txt`：未修对照与修复后的 `check_docs.py` 输出。
- `README.md`：本说明。

## 5. 状态与边界

- `OPEN-HYG-DOCIMG-01` 已关闭（P3）；关闭后 2026-12-28 分区实际余 0 个 P1/P2 + 6 个 P3（含 1 个 drvupd WIP 旁路项 `OPEN-HYG-STATIC-DRVUPD-01`）。
- 验证覆盖 `docs/**/*.png` 魔数、逐文件像素等价与门禁前后对照；未验证所有第三方按 MIME 分发器/历史归档工具对改后 PNG 的展示，未触碰 WIP 的 `tools/gen_modern_cursor.py`、未 push。
