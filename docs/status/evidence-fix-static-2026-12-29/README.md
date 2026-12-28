---
title: "修复证据：OPEN-HYG-STATIC-01 syscall 静态暂存缓冲与计数器并发竞争（2026-12-29）"
status: active
sys_version: 0.69.1
updated: 2026-12-29
owner: status
source_of_truth: kernel/arch/x86_64/syscall64_full.c
---

# 修复证据：`OPEN-HYG-STATIC-01`（P3，syscall 路径静态缓冲/计数器 SMP2 竞争）

## 1. 问题与根因

- `HEAD` 中 `kernel/arch/x86_64/syscall64_full.c` 的 `sys_event_log_pull()` 使用 `static event_log_entry_t recs[EVENT_LOG_PULL_MAX]`，`wrap_cap_audit()` 使用 `static cap_audit_rec_t recs[64]`，`wrap_weather_fetch()` 使用 `static uint8_t resp[...]`/`body[...]`，`wrap_syslog_tcp_send()` 使用 `static uint32_t src_seq` 自增；这些调用均无锁保护且对可并发 syscall 开放。
- 后果：SMP2 上父/子进程同时调用 `SYS_EVENT_LOG_PULL`（或 `SYS_CAP_AUDIT`）时，先完成的调用在 `copy_to_user` 前其共享缓冲可能被另一调用覆盖，句柄快照出现首条/序列错乱；天气拉取跨阻塞 HTTP 会互相覆写响应；`src_seq` 非原子递增可能复用同一源端口。
- 未修对照 QEMU/OVMF 实测：`static_race_probe.elf` 父子并发 5000 次 `SYS_EVENT_LOG_PULL`，子进程检测到快照首条被另一调用覆盖（`seq` 与基线不符），以退出码 12 失败，父进程记录 `child=3072`（wait status）并输出 `[STATIC] FAIL event concurrent`；见 `serial-prefix.txt`。

## 2. 修复内容

仅修改 `kernel/arch/x86_64/syscall64_full.c`（产品差异见 `syscall64-static-fix.diff`，不含工作区 drvupd WIP）：

- `sys_event_log_pull()`：将 `static recs[EVENT_LOG_PULL_MAX]` 改为每次调用 `kmalloc(EVENT_LOG_PULL_MAX * sizeof(event_log_entry_t))`，分配失败返回 -1；`copy_to_user` 失败/正常路径均 `kfree`，`out_last_seq` 写失败语义保持原样。
- `wrap_cap_audit()`：将 `static recs[64]` 改为每次调用 `kmalloc(64 * sizeof(cap_audit_rec_t))`；`n<=0`、`copy_to_user` 失败与成功路径均成对 `kfree`。
- `wrap_weather_fetch()`：将 `static resp/body` 改为每次调用 `kmalloc(HEPU_WEATHER_BODY_MAX + 1024u)` 与 `kmalloc(HEPU_WEATHER_BODY_MAX)`；分配失败(-1)、HTTP `<0`(-3)、非 2xx(-4)、空正文(-5)、`copy_to_user` 失败(-1) 与成功返回前全部成对 `kfree`。
- `wrap_syslog_tcp_send()`：保留 `static uint32_t src_seq` 作为全局序号，改用 `__sync_fetch_and_add(&src_seq, 1u)` 原子递增后再取模 32 选择 5514..5545 源端口；未改连接/重试/FIN 行为。
- 未触碰工作区未提交的 drvupd WIP；其中 `wrap_driver_repo_fetch()` 在 WIP 中也有同构 `static resp/body`，已登记为 `OPEN-HYG-STATIC-DRVUPD-01`（P3）待 WIP 收口处理。

## 3. 验证

- 基线 `3066bcb4` 干净 `git archive HEAD` 副本 `/tmp/hepu-static-verify` 应用补丁：64 位内核 `rc=0`、26 warnings/0 errors、`hepu-kernel64.bin` 1,065,720 B（md5 `68ca7e800523339ef17bfbcdebf234aa`）；用户态 `rc=0`、3 warnings/0 errors；gnu-efi/hepboot UEFI 均 `rc=0`。
- 临时探针 `static_race_probe.c`（仅存在于 `/tmp` 验证树与镜像，**非产品提交**）QEMU/OVMF 1024MB SMP2 `-nic none`：
  - 事件日志：`event baseline n=20`；父进程（CPU0）与 fork 子进程（CPU1）屏障同步后各 5000 次拉取快照，校验 `after_seq=0` 基线前缀与 `after_seq=base[0].seq` 的后续序列递增、`last_seq` 一致，`event parent=0 child=0`。
  - 能力审计：先触发 300 次 `SYS_MMAP(MAP_PHYS)` 拒绝记录填满 256 条审计环，再父子并发各 2000 次触发拒绝并读取 64 条审计记录，校验每条 `ts=0/reason=5/required_rights=3/handle_idx=-1`，`cap_audit parent=0 child=0`。
  - 最终 `[STATIC] RESULT: PASS`、退出码 0、`fault_markers: []`。
- 负向对照：同一探针在恢复 `HEAD` 版 `syscall64_full.c` 的对照内核（md5 `0d03a465fa8c26e598377bb327430e52`）上事件日志子进程退出码 12、`[STATIC] FAIL event concurrent`、退出码 2、0 fault，见 `serial-prefix.txt`。

## 4. 证据文件

- `serial-fix.txt` / `serial-prefix.txt`：修复后与未修对照完整串口文本（CR/控制字符已清洗）。
- `run_probe.py`：QEMU/OVMF SMP2 启动、串口登录并执行 `/bin/static_race_probe.elf` 的取证脚本（`STATIC_IMGDIR`/`STATIC_RUN`/`STATIC_EXPECT` 控制）。
- `static_race_probe.c`：用户态 SMP2 父子并发探针源码（临时夹具，未纳入产品代码）。
- `syscall64-static-fix.diff`：`HEAD` 到修复版本的 `syscall64_full.c` 差异（不含工作区 drvupd WIP）。
- `build-summary.txt`：干净构建、镜像与两套 QEMU 运行摘要。

## 5. 状态与边界

- `OPEN-HYG-STATIC-01` 已关闭（P3）；关闭后 2026-12-28 分区开放项实际为 0 个 P1/P2 + 10 个 P3，另新增 WIP 旁路项 `OPEN-HYG-STATIC-DRVUPD-01`（P3），合计 11 个 P3（此前标题/记录中的“12 P3”沿用了含已关闭 `OPEN-HYG-STR-01` 的旧计数，本轮已核对更正）。
- 验证仅覆盖 64 位内核 QEMU/OVMF SMP2：`SYS_EVENT_LOG_PULL`/`SYS_CAP_AUDIT` 并发与 `kmalloc/kfree` 主路径已实测；`wrap_weather_fetch` 因 `-nic none`/exe 门禁未做运行时 HTTP 拉取，`wrap_syslog_tcp_send` 因无网络只做源码核对（未实测跨核源端口轮转）；未跑 32 位内核、未上真机、未 push。
- 主工作区 `syscall64_full.c` 中用户未提交的 drvupd WIP 保持未暂存未提交。
