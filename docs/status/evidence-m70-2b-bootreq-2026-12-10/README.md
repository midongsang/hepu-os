---
title: M70-2b legacy 分辨率请求扇区证据（2026-12-10）
status: active
sys_version: 0.68.1+（未发版）
updated: 2026-12-10
owner: status
source_of_truth: docs/planning/M70_DISPLAY_MODES_PLAN_2026-12-10.md
supersedes: null
---

# legacy "重启后生效" 真正生效

## 问题

单镜像（legacy）没有 ESP，`hs_display_set_resolution()` 只能写 FAT32 上的
`HEPBOOT.CFG`；写失败后只提示 "Write failed"，而 stage2 也从来不读这个文件。
于是 Settings 上的"重启后生效"是一句兑现不了的话。

## 变更

- 内核 `kernel/arch/x86_64/hs_fat32.c`：新增 `hs_boot_req_display(w,h)`，
  把 `HPDM` + w/h + version 写进 **LBA32**（stage2 的启动选择扇区在 LBA33，
  两者互不干扰）。只在**没有 ESP** 时写，GPT 的 LBA2..33 是分区项数组，不碰。
- 桌面 `hpdesk.c`：FAT32 写失败后退回这个扇区，提示改为
  `Saved for next boot. Reboot to apply.`，并显示在按钮下方。
- stage2 `stage2_64.S`：新增 `load_display_req`（EDD 读 LBA32、校验 `HPDM`），
  在 `vbe_scan_and_pick` 里**优先**按请求模式在候选表里找并试设；找不到或不支持
  就回落到原偏好表，不会因为一条坏记录卡住。
- 顺带：锁屏左下角版本号原本硬编码 `HEPU OS 0.63.0`，改为 `HEPU_VERSION` 宏，
  现在显示 `HEPU OS 0.68.1`。

## 实测（QEMU `-vga cirrus`，1024×768×16，可写镜像 /tmp/m70_req.img）

1. Settings → Display 点 `1280x1024`：
   串口 `[DISPLAY] boot req 1280x1024 -> LBA32`；
   LBA32 十六进制 `4850444d 0005 0004 01…`（'HPDM', 1280, 1024, ver=1）；
   LBA33 仍是 `HPCF` + choice=1，未被破坏。
2. 关机重启同一镜像：
   串口 `[M70] vbe candidates=0007` → `[M70] req=0500x0400` →
   `[M70] req picked=0500x0400x0010`，锁屏 1280×1024，版本号 0.68.1。
3. 截图：`shots/settings_saved_reboot_cirrus.png`、`shots/boot_applied_1280x1024.png`。

## 边界

- 请求是持久的：它会在之后每次启动压过"自动挑最佳"，直到用户再改或清掉 LBA32。
  换到不支持该模式的显示器时会自动回落偏好表，不会黑屏。
- LBA32 属于镜像保留区（MBR 之后、stage2 LBA34 之前）；把本系统装到别人已有分区
  布局的磁盘上时这条假设需要复核。
