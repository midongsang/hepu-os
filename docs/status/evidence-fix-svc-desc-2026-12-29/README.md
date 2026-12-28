---
title: "修复证据：OPEN-SVC-DESC-01 services.c 服务描述越界覆盖 status_func（2026-12-29）"
status: active
sys_version: 0.69.1
updated: 2026-12-29
owner: status
source_of_truth: kernel/sched/services.c、kernel/include/services.h
---

# 修复证据：`OPEN-SVC-DESC-01`（P2，服务描述越界覆盖相邻字段）

## 1. 问题与根因

- `SERVICE_DESC_LEN = 64`，`service_def_t.description` 位于 offset 32..95，`status_func` 位于 offset 120..127。
- `services_register_resident()` 原用 `strcpy` 写入 83 字符描述（84B 含 NUL），越界覆盖 `type/start_policy/start_func` 前部；后续代码重设这些字段，掩盖了问题。
- `services_start_boot()` 的 `svc-probe` 分支原用 `strcpy` 写入 92 字符描述（93B 含 NUL），写入 offset 32..124，直接覆盖 `status_func`（offset 120..127）低 5 字节，且该分支未重设 `status_func`。
- 修复前 QEMU/OVMF 复现（`SVC_PROBE=1` 对照内核）：`svc-probe` 第 4 次启动进入 ACTIVE/HEALTHY 后，`services_monitor_tick()` 调用被污染的函数指针：
  - `EXCEPTION vector=0xE error=0x10 rip=0x65727574`，`CR2=0x65727574`，随后 `PANIC-0E`。
  - `0x65727574` 是 ASCII `"ture"`（小端），正是旧描述尾部 `fixture` 的字节写入 `status_func` 低 4 字节的证据，确认不是推测而是真实控制流劫持/页故障。见 `serial-prefix.txt`。

## 2. 修复内容

`kernel/sched/services.c`：

- 增加 `_Static_assert` 校验 `service_def_t.description` 大小等于 `SERVICE_DESC_LEN`。
- 增加 `svc_copy_description(dst, cap, src)`：按容量截断、始终写 NUL、`memcpy` 复制；所有服务描述赋值（network/gui/audio/heartbeat/residentd/5 个 stub/svc-probe）统一改走该 helper，不再有无界 `strcpy`。
- `residentd` 描述缩短为 `" AP userland resident daemon (/data, log, boot-late)"`（52 字符）。
- `svc-probe` 描述缩短为 `" TEST PROBE (switch-gated): 3 starts fail, then healthy"`（55 字符），并显式 `def.status_func = 0;`。
- `services_register()` 入库后对 `def.name[SERVICE_NAME_LEN-1]` 和 `def.description[SERVICE_DESC_LEN-1]` 强制补 NUL 兜底。

`kernel/kunit/kunit_system_manager.c`：

- 新增 `service_desc_bounded` 用例：检查所有已注册服务描述在 `SERVICE_DESC_LEN` 内有 NUL 终止；检查 `residentd` 描述非空且长度 < 64、`status_func` 非空（未被覆盖）。该文件仅在 32 位构建编入，32 位内核编译通过但本轮未运行 32 位 KUnit；64 位行为由 QEMU 探针实跑覆盖。

## 3. 验证

- 干净 `git archive HEAD`（`91f2f15e`）副本仅替换上述两个源文件。
- 64 位内核常规构建：`rc=0`、26 warnings/0 errors（与基线一致，`services.c` 无告警）、`hepu-kernel64.bin` 1,065,144 B，md5 `724d5f76f3562634a5e242e0e1b967ca`。
- 64 位内核 `SVC_PROBE=1` 构建：`rc=0`、26 warnings/0 errors，md5 `3c58591c997bb7557bd8ae3f0cde3074`；用户态 `rc=0`/3 warnings；`tools/gnu-efi` 与 `tools/hepboot/uefi` `rc=0`。
- 32 位内核构建：`rc=0`、99 warnings/0 errors（基线 99，含新增 KUnit 用例编译）。
- QEMU/OVMF（QEMU 6.2 TCG、1024MB、SMP2、`-nic none`、串口 unix socket）实跑 `SVC_PROBE=1` 修复内核：
  - 串口记录 `svc-probe` 前 3 次 start 失败、退避重试后 `[SERVICES] started: svc-probe (healthy)`；
  - `service status svc-probe` 显示 `active healthy`，`desc= TEST PROBE (switch-gated): 3 starts fail, then healthy`，随后 `deps=0` 正确显示；
  - `service list` 显示 8 个服务均 active/healthy 统计正常；
  - 整份串口 0 次 `PANIC`/`STACK SMASH`/`EXCEPTION`。见 `serial-fix.txt`。
- 负向对照：同 `SVC_PROBE=1` 构建但保留 HEAD 旧 `services.c`，在第 4 次启动后立即出现上述 `rip=0x65727574` 页故障并 `PANIC-0E`；见 `serial-prefix.txt`。两份镜像均由 `devrun/mkimg64.sh` 生成，已核对本内核产物进入镜像。

## 4. 证据文件

- `serial-fix.txt` / `serial-prefix.txt`：修复后与未修对照完整串口文本（控制字符已转为可读 `?`）。
- `run_probe.py`：本轮 QEMU/OVMF 启动与 `service status/list` 串口取证脚本（脚本内宿主路径为本次环境，复现时按环境调整；通过 `SVC_IMGDIR`/`SVC_RUN`/`SVC_EXPECT_NO_FAULT` 控制）。
- `services-diff.txt`：本轮相对基线 `91f2f15e` 的完整源码补丁（含 KUnit 用例）。
- `build-summary.txt`：构建警告、内核产物摘要与 QEMU 结论。
- 既有布局原始证据：`docs/status/evidence-hygiene-2026-12-28/services-layout.txt`。

## 5. 状态与边界

- `OPEN-SVC-DESC-01` 已关闭（P2）；当前轮次新增开放项余 2 个 P1/P2（`OPEN-FS-WRITE-01`、`OPEN-FS-PIPE-RACE-01`）+ 12 个 P3。
- 本轮未改 `services.h` 结构体容量与 ABI；仅约束写入和缩短两处超长文案，所有服务描述文案维持在 63 字节以内，未改变服务状态机与依赖逻辑。
- 未运行 32 位 QEMU/KUnit、未上真机、未 push；未触碰工作区 drvupd WIP。