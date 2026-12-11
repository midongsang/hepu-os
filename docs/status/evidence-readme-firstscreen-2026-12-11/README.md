# README 首屏收口证据（2026-12-11）

状态：首屏结构已改；`check_docs` 0 error/0 warn；最新 Release 下载地址回读为
`v0.69.1/hepu64_uefi.img`。

## 改动

首屏只保留：

- 一句话定位
- 一张 64 位桌面实拍
- 版本 / 许可证 / QEMU 三个徽章
- 三条命令：下载、启动、截图
- 原有三条能力说明

原来的“快速开始”后半段改成“从源码构建”，构建依赖、编译命令和 QEMU 手工命令
留在该节，不再占首屏。

## 验证

```text
python3 tools/check_docs.py
=== docs CI 检查 ===
当前版本: 0.69.1
warns=0 errors=0
```

- `raw/check_docs.txt`：文档检查输出与退出码。
- `raw/readme-head.txt`：改动后的 README 前 58 行。
- `raw/release-redirect.txt`：`releases/latest/download/hepu64_uefi.img`
  302 到 `releases/download/v0.69.1/hepu64_uefi.img`。

## 边界

只验证了 Markdown 结构与 Release 地址，没有在 GitHub 网页上做逐像素首屏截图。
首屏图片仍是现有的 `desktop-64-0.68.0.jpg`；要换成 v0.69.1 实拍，等 P0-4
首屏素材一起更新。
