---
title: "M5 范围决定（steamcmd 过渡路线）"
status: active
updated: 2026-12-15
owner: planning
---
# M5 范围决定（steamcmd 过渡路线）

日期：2026-12-15　状态：生效

## 三行结论

1. **CS 1.6 是可达目标**：`Xorg(fbdev) + GLX(swrast) + 32 位 glibc` 三件套齐了就能跑，路径已由 M2-07/M2-08/M5-01 覆盖。
2. **Steam 客户端 GUI 是远期**：CEF/GTK2/NSS 这一坨不放进主力系统关键路径，缺 GUI 不阻塞"游戏可玩"。
3. **`steamcmd` 作为过渡取证**：证明"账号登录 + 库可见 + 游戏可下载"，标注为 `M5-00`，**不算 M5 完成**。

## 为什么 steamcmd 不是绕过，但也不是捷径

- 它绕掉的是 **Steam 客户端 GUI**（CEF 渲染 + GTK2 + NSS + 一堆 X11 扩展），不是图形栈。
- CS 1.6 是 GoldSrc：要 **X11 + OpenGL** 才能出画面，`xash3d` 同样要 SDL/GL。
  所以 **steamcmd 不减少 M2-07/M2-08 的必要性**，只减少 M5 的 GUI 部分。
- `steamcmd` 自身是 32 位程序，依赖 32 位 glibc 2.17+、`libstdc++`、以及它自带的 OpenSSL；
  内核里那套自写 TLS 1.2 帮不上它——这条依赖属于 `M5-01` 的清单。

## 验收口径

| 项 | 判定 |
|---|---|
| `steamcmd` 登录成功、`app_update 10` 拉到 CS 1.6 资源 | `M5-00` 取证达成（写进 evidence，不算 M5） |
| `xash3d` 在 HepuOS 的 Xorg+GLX 里进主菜单、开局 | 「游戏可玩」达成，M5 仍差客户端 GUI |
| 真 Steam 客户端在兼容层里起登录界面 | `M5-01` 达成 |
| 客户端登录 + 库 + 启动 CS 1.6 进服务器打完一局 | **M5 完成**（唯一口径） |

## 不变的红线

- Steam 客户端与游戏必须跑在 HepuOS 的 Linux 兼容层里；宿主代跑只作对照。
- 任何"跳过 X11/GL"的取巧路径（桩库、静态重编游戏冒充原版）不计入验收。
