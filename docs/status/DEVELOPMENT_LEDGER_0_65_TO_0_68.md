---
title: 0.65.0 → 0.68.0 开发台账
status: active
sys_version: 0.65.1
updated: 2026-12-09
owner: status
source_of_truth: docs/status/OPEN_BUGS.md, docs/status/VERSIONING.md
supersedes: null
---

# 0.65.0 → 0.68.0 开发台账

## 用途与边界

本台账记录 `0.65.0` 之后、`0.68.0` 正式发布之前的开发期变更。`M66`、`M67`、`M68`
是内部里程碑，不是正式版本号：不打 `v0.66.0` / `v0.67.0` tag，不发 GitHub Release，
`version.h` 在 `0.68.0` 收口前保持 `0.65.0`。

- `OPEN_BUGS.md` 仍是 bug 状态与证据的事实源；本台账只引用编号。
- `VERSIONING.md` 只记录正式版本；`0.68.0` 收口时才新增历史条目。
- 每个 `feat` / `fix` / `hardening` 提交至少登记一行；里程碑出口要有门禁/压力证据。
- 普通修复不 bump 版本；只有四类紧急问题走 `0.65.1` hotfix，并在“归属”列标记。

## 记录字段

| 字段 | 写法 |
|---|---|
| 日期 | `YYYY-MM-DD` |
| 里程碑 | `M66` / `M67` / `M68` / `hotfix` |
| 类型 | `feat` / `fix` / `hardening` / `docs` / `release` |
| 编号 | `OPEN-05`、`SEC-02`、`P2-3`；无编号写主要范围 |
| 提交 | 7–12 位 commit SHA |
| 影响 | 一句话说明改了什么、影响谁 |
| 验证 | 门禁、探针、E2E、压测或证据目录 |
| 归属 | `0.68.0`；紧急 hotfix 写 `0.65.1` |

## 基线

| 日期 | 里程碑 | 类型 | 编号 | 提交 | 影响 | 验证 | 归属 |
|---|---|---|---|---|---|---|---|
| 2026-12-09 | 基线 | release | — | `0e5b92a` | 0.65.0 正式发布；64 位 logd TLS1.2 远程 syslog | `GATE64: PASS`、TLS E2E PASS、双镜像 Release | 已发布 |

## M66：稳定化与发布硬化

范围：0.65 发布硬化、SEC-02/SB-25 clone 生命周期与 SMP2 并发、OPEN-05 日志原子性。

| 日期 | 里程碑 | 类型 | 编号 | 提交 | 影响 | 验证 | 归属 |
|---|---|---|---|---|---|---|---|
| 2026-12-09 | M66 | fix | SWAP-01 | `2f0474e`、`b4d6df7` | IDE PIO 未确认 `BSY=0 && DRQ=0` 就发下一条命令，命令后缺 400ns；1KB ext2 块首扇区偶发写丢；1KB 块读仍走多扇区 PIO；SMP2 下 `blk_cache` 全局槽/LRU 无锁可能互相覆盖；`blk_cache` 写后立即更新缓存掩盖盘上坏页 | 坏页既有 `q0=0/q511=tag`，也有 `q0=tag/q511=0`；`b4d6df7` 缓存全路径加锁、键盘 IRQ OBF 检查、IDE 1KB 块读写均拆单扇区；修复镜像 `gate64` 10/10，发布构建同字节 10/10、UEFI 3/3、32/64 `gate.sh` PASS；证据 `docs/status/evidence-v0651-2026-12-09/` | `0.65.1`（数据丢失，hotfix 类别） |
| 2026-12-09 | M66 | hardening | REL-02 | `c8f0a07`、`4ad8068` | COM1 RX FIFO 在 IRQ4 与 shell 轮询间无锁，SMP2 首字符重复；用户探针逐字符 write 导致 `RESULT` 被 resident 日志插断 | UART RX 加 irqsave 锁；18 个探针改整串 write；`gate64` 10 轮无重复首字符/假失败 | `0.65.1` |
| 2026-12-09 | M66 | fix | REL-03 | `abcde19`、`b4d6df7` | PS/2 键盘 IRQ1 与 syscall 轮询在 SMP2 同时读 `0x60`，重复解码同一 scancode；轮询读走后挂起 IRQ1 又空读上一字节，用户 shell 出现 `daate`/`ppid`/`helllo` | 键盘中断/轮询/缓冲统一 irqsave 锁；IRQ 侧只处理 `OUTPUT_FULL && !AUX`；`gate64` 10 轮无重复字符 | `0.65.1` |
| 2026-12-09 | M66 | hardening | REL-04 | `b4d6df7` | 块缓存全局槽/LRU/命中计数无锁，SMP2 换出线程与 resident/其他 I/O 可能同时选同一 victim，后写覆盖前写；IDE 1KB 块读路径未拆单扇区 | 缓存读/写/失效/flush/stats 统一 irqsave 锁；1KB 块读也拆单扇区；修复镜像 10/10 `gate64` | `0.65.1` |
| 2026-12-09 | M66 | hardening | REL-01 | `1aa3eaa` | 发布资产门禁 `tools/release_gate.sh` 与 UEFI 冷启动门禁 | 3/3 资产复核通过，但 10 轮暴露 SWAP-01；`v0.65.0` Release 已撤下 | `0.65.1` |
| 2026-12-09 | M66 | hardening | OPEN-05 | `8fec1fb` | append+cursor 不是物理单事务：旧游标写先 unlink 再 create，掉电可让游标消失并整段重放；尾部恢复在 EOF 也扫描半行，半行 seq 可被推进后不再重放 | cursor 改为 `.cursor.tmp` 落盘+fsync 后 rename，启动读正式名与 tmp 最大值；恢复只统计换行完整行；结论为日志是提交记录、cursor 是派生检查点，at-least-once、重复窗口≤最后一批；32/64 全量 `gate.sh` PASS；见 `docs/design/OPEN05_LOG_ATOMICITY_DECISION.md` | `0.68.0` |
| 2026-12-09 | M66 | hardening | SEC-02 | `8a83e22` | fork 子进程 6 条 clone 线程在 SMP2 下全部 created 后不退出，子进程被 watchdog 杀掉并触发 logd 栈破坏；根因是 direct wait 按核屏蔽 uthread tick、线程时间片按 CPU 记账被 owner 切换清零、fork 子进程未登记主线程槽导致首条 clone 线程入口帧被覆盖 | 新增 `clone_stress`：父 fork 子进程，父子各 6 条 `CLONE_VM` 线程各 20000 次原子计数；同一镜像 `gate64` 4/4 PASS，父子均 `started=6 done=6 sum=120000 waitpid(status=0)`；32/64 全量 `gate.sh` PASS；证据 `docs/status/evidence-m66-clone-2026-12-09/` | `0.68.0` |

**出口条件**：`gate64` 连续 10 次 PASS；OVMF 启动 `hepu64_uefi.img` 进桌面；物理 UEFI 真机从 U 盘进桌面；
SMP2 父子并发 clone 压力无丢线程（线程同核亲和；跨核迁移/负载均衡仍归后续）；日志 append+cursor 重复窗口有明确结论；SWAP-01 已关闭（QEMU 门禁已关，裸机 UEFI 仍待 M66 真机项）。

## M67：服务与存储

范围：OPEN-06 通用 IPC、OPEN-08 fsck/图形登录、P2-1 安装器保留 `/cfg`。

| 日期 | 里程碑 | 类型 | 编号 | 提交 | 影响 | 验证 | 归属 |
|---|---|---|---|---|---|---|---|
| — | — | — | — | — | 尚无记录 | — | — |

**出口条件**：两个客户端并发请求、服务崩溃恢复、注入损坏后 fsck 修复、重装后 `/cfg` 保留。

## M68：桌面与系统管理

范围：P2-3 任务管理器、P2-4 文件管理器、P2-5 设置、P1-6 视觉增强、P2-6/7 多语言与
Dock 应用。完成后一次性收口 `0.68.0`。

| 日期 | 里程碑 | 类型 | 编号 | 提交 | 影响 | 验证 | 归属 |
|---|---|---|---|---|---|---|---|
| — | — | — | — | — | 尚无记录 | — | — |

**出口条件**：每个用户可见路径有截图/运行证据；完整 32/64 门禁通过；文档、ABI、发布证据
和双镜像齐备后，才 bump `0.68.0`、打 tag、发 Release。
