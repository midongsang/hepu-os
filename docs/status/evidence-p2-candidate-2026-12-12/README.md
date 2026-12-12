# P2 32/64 候选镜像冻结（2026-12-12）

## 结论

三份候选镜像已构建并冻结，字节与哈希如下。P1 三台真机仍未开始，
本目录不能替代真机签字。

## 文件

| 文件 | 大小 | SHA256 | 验证 |
|---|---:|---|---|
| `hepu32_rootfs.img` | 18,874,368 | `7c32d7629df79cd35d597916e74ab98386e2e2c39f08eb06c991b9e9693db628` | QEMU i386 512MB：ext2 rootfs @ LBA 4096，`src=vfs`，`[UDESK] main loop alive` |
| `hepu64_single.img` | 268,435,456 | `baab888e98b1292edeef2559d54c4fcf97c53f52531951d74799f21ddc2cc0bc` | `gate64.sh`：shell UP、shell SMP2、desktop SMP2 全 PASS |
| `hepu64_uefi.img` | 310,395,904 | `90972e3459d22863b653896bbbd6c2a3da4be296fdc3d9f45eea359b17777661` | `uefi_release_gate.py` 1/1 clean OVMF vars：`desktop=udesk`、`graphical=True`、`panic=False` |

完整 `SHA256SUMS` 和 `manifest.json` 在同目录。镜像本体在
`dist/candidate-2026-12-12/`，该目录被 `.gitignore` 忽略，不入库。

## 来源

- 镜像源码提交：`0a2ecec01b2c20bc6f569e90f47a1c62ffa59248`
- 32 位构建：`tools/make_32bit_disk.sh dist/candidate-2026-12-12/hepu32_rootfs.img`
- 64 位 Legacy：`HEPU_IMG=... bash tools/make_single_img64.sh`
- 64 位 UEFI：`HEPU_BASE_IMG=... HEPU_UEFI_IMG=... python3 tools/make_uefi_img.py`

镜像构建后只改了发布门禁脚本（`2783eb6`，接受 ring3 udesk 标记），
没有改内核或镜像内容。

## 证据

- `32-bios-serial.txt`：32 位候选盘串口
- `64-legacy-gate.txt`：64 位 Legacy 候选 `gate64.sh` 输出
- `64-uefi-gate.txt`：64 位 UEFI 候选冷启动门禁输出
- `64-uefi-serial.txt`：UEFI 候选串口，含 `[UDESK] main loop alive`

## 边界

- 32 位候选只验证了 512MB；1GB 已在同一提交的发布形态证据中验证。
- 64 位 UEFI 候选只跑了 1 次 clean-vars；正式发布门禁默认要求 3 次。
- P1 三台真机（UEFI x86_64、legacy BIOS 32 位、8GB+ SMP2）仍需上物理机。
