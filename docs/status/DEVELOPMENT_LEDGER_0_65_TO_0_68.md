---
title: 0.65.0 → 0.68.0 开发台账
status: active
sys_version: 0.69.1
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
| 2026-12-09 | M67 | feat | OPEN-06 | `da86a41` | 新增独立 64 位 `ipc64` 邮箱：16 队列/每队列 32 条/消息 268 B，owner 先 create、进程退出销毁；接线 `SYS_IPC_SEND(12)`、`SYS_IPC_RECV(13)`、`SYS_IPC_QUEUE_CREATE(243)`，`SYS_MAX=244`；residentd 启动即建邮箱并把 PID 发布到 `/resident.pid`；双 fork 客户端并发 ping 探针接入 gate64 smp2。同提交修复 SMP2 全局 `g_syscall64_handled` 竞争导致合法 syscall 被误判 Unknown，以及 IPC 256/268 B 内核栈缓冲触发 stack canary 的问题。 | 最终提交重建镜像 `hepu64_m67_ipc_final.img` 连续 10 次 `gate64 --smp 2` PASS，每次串口 `[IPC] RESULT: PASS`；同提交全量 `tools/gate.sh` PASS（32/64 构建、VFS、p3-security 2/2/0、KUnit 3/3、64 位 shell UP/SMP2 + desktop SMP2、布局审计）；32 位 `make -j4` 成功；`gen_syscall_doc.py --check` PASS（117 registered / 78 semantic / 0 stub）；设计见 `docs/design/M67_OPEN06_IPC.md`，证据见 `docs/status/evidence-m67-ipc-2026-12-09/` | `0.68.0` |

| 2026-12-09 | M67 | feat | OPEN-08 | `85c1384` | 64 位 `fsck --fix` 增加目录/inode 安全修复：非法目录项 `rec_len` 收敛、越界/未分配 inode 目录项清 inode、零块孤儿 inode 回收；带数据块孤儿只报不释放。图形登录接入 `/users.conf` 附加账户：登录页 Tab/点击切换，机主走 `auth64`、附加账户走 `accounts64_authenticate()`，新增内存会话覆盖层并在注销清回机主。 | QEMU 注入 `rec_len=4` 与零块孤儿 inode，修复后 `cat` 原文件可读、`[FSCK] RESULT: CLEAN`、host `e2fsck` clean；QEMU 桌面 PS/2 Tab 从 owner 切到 alice，`alicepw` 登录成功并进入解锁淡出；32 位 `make -j4` 成功；证据见 `docs/status/evidence-m67-open08-2026-12-09/`，设计见 `docs/design/M67_OPEN08_FSCK_LOGIN.md` | `0.68.0` |
| 2026-12-09 | M67 | feat | P2-1 | `85c1384` | 安装器重装保留 `/cfg`：目标旧 P2 有 ext2 时跳过格式化；克隆 MBR 后按根分区槽补 P2/P3 项；启动挂载跳过根分区、按数据分区顺序映射 `/cfg`/`/data`；`hd0pN` 跳过保护性 MBR/ESP 项。 | 目标盘预置 `/keepdir/keep.txt=CFG_PRESERVE_2026`，安装串口 `[保留]`、`P2 保留现有 ext2`；安装后 MBR 根/P2/P3 三项，P2 `debugfs` 内容仍在、host `e2fsck` clean；目标盘启动 `[MOUNT-OK] P0x2` 且 `cat /cfg/keepdir/keep.txt` 返回 `CFG_PRESERVE_2026`；证据见 `docs/status/evidence-m67-open08-2026-12-09/` | `0.68.0` |

**M67 剩余**：无（OPEN-06、OPEN-08、P2-1 已完成并有证据）；M67 可签退，进入 M68。


**出口条件**：两个客户端并发请求、服务崩溃恢复、注入损坏后 fsck 修复、重装后 `/cfg` 保留。

## M68：桌面与系统管理

范围：P2-3 任务管理器、P2-4 文件管理器、P2-5 设置、P1-6 视觉增强、P2-6/7 多语言与
Dock 应用。完成后一次性收口 `0.68.0`。

| 日期 | 里程碑 | 类型 | 编号 | 提交 | 影响 | 验证 | 归属 |
|---|---|---|---|---|---|---|---|
| 2026-12-10 | M68 | fix | P2-4 | `2ad0538` | 桌面级 F9 平铺快捷键在应用按键之前消费，Files 的 F9 Paste 永远收不到；焦点为 Files 时跳过全局平铺，F9 落到文件管理器 | QEMU 64 位：`/` 复制 `c64.txt` 后在 `/usr` 粘贴成功，窗口未平铺；F3 属性正常；证据 `docs/status/evidence-m68-p24-files-2026-12-10/` | `0.68.0` |
| 2026-12-10 | M68 | fix | P2-5 | `2ad0538` | Settings 已可见时同名窗口循环仍落到新建分支，Dock 每点一次多开一个窗口；新建后又未 focus，点击落到下层 Files。改为同名窗口统一恢复并 focus，新建后也 focus | QEMU 64 位：重启仅一次 `[WM] create Settings 600x560`，导航切 System、语言切中文并重启保持；证据 `docs/status/evidence-m68-p25-settings-2026-12-10/` | `0.68.0` |
| 2026-12-10 | M68 | feat | P2-7 | `2ad0538` | Calculator/Notes/About 从 `App content rebuilding` 占位改为真实窗口；Notes 增加可点击 Save/Clear，并修正 `ext2_64_write_file()` 成功返回字节数却被当 0 判断的保存失败 bug | QEMU 64 位：Calculator `1+2=3`；Notes 点击 Save 显示 `Saved /notes.txt`、重启回读同一内容、主机 `debugfs cat` 一致；About 显示真实系统信息；证据 `docs/status/evidence-m68-p27-apps-2026-12-10/` | `0.68.0` |
| 2026-12-10 | M68 | fix | 启动层 | `2ad0538` | M68 内核达 1,377,528 B，超过 stage2 42×32KB=1,312.5KiB 加载槽，尾部截断导致长模式入口反复重启；64 位内核起始 LBA 2000→1800，stage2 块数 42→44（1.375MiB），上界 LBA4616 距 32 位内核 LBA4700 仍有 84 扇区 | 同镜像 QEMU 正常进桌面；`work/m68_notes_reloaded.png`、`docs/status/evidence-m68-p27-apps-2026-12-10/`；32/64 全量门禁待 M68 出口统一跑 | `0.68.0` |
| 2026-12-10 | M68 | feat | P2-3 | `afb650b` | 任务管理器进程行可点击选中，End Task 二次确认（Enter 执行/Esc 取消），PID<100 内核线程禁用；`process64_snapshot` 外合入 active ELF 用户进程，`/bin/resident` 在进程页可见；任务管理器内容区点击从误嵌的标题栏分支移到 `top_win` 派发 | QEMU 64 位 SMP2：`work/m68_final_row.png` 选中 PID 100，`m68_final_confirm.png` 确认态，`m68_final_after.png` 结束后服务监督重启 residentd；串口 `[TASKMGR] end pid=100 rc=0`；证据 `docs/status/evidence-m68-p23-2026-12-10/` | `0.68.0` |
| 2026-12-10 | M68 | feat | P1-6 | 未提交 | 壁纸切换增加 16 帧 Crossfade，只对壁纸层叠旧缩放缓存的递减 alpha，窗口/文字/图标始终用新帧；旧缓存所有权移交 `g_wp_fade_old`，`hs_anim_active()` 在淡化期保持重绘。第一版全屏 1/2 降采样混合导致文字糊化，已废弃 | QEMU 64 位：`m68_fade_fast_2.png` 蓝橙混合中间帧、Settings 文字清晰；`m68_fade_fast_6.png` 落到 Dusk；串口 `[WALLPAPER] sel=3 fade=1`、`[WALLPAPER] fade done`；证据 `docs/status/evidence-m68-p16-visual-2026-12-10/` | `0.68.0` |
| 2026-12-10 | M68 | feat | P2-6 | 未提交 | 任务管理器中文化：`m_zh()`/`m_tab_name()`，标题 `任务管理`、页签 `进程/设备`、按钮 `结束任务`、表头 `PID 名称 CPU MEM 优先级 核心 时间 状态`、底部提示与结束确认/成功/失败文案中文；`en_US` 下仍英文 | QEMU 64 位：Settings 切中文重启保持 `[L10N] language: zh_CN`；`m68_taskmgr_i18n_zh2.png` 中文标题/页签/按钮/表头，`m68_taskmgr_i18n_en.png` 英文基线；证据 `docs/status/evidence-m68-p26-i18n-2026-12-10/` | `0.68.0` |

**出口条件**：每个用户可见路径有截图/运行证据；完整 32/64 门禁通过；文档、ABI、发布证据
和双镜像齐备后，才 bump `0.68.0`、打 tag、发 Release。
