---
title: "CI 修复记录：QEMU smoke marker 与原生 ELF 入口栈对齐（2027-01-01）"
status: active
sys_version: 0.69.1
updated: 2027-01-01
owner: status
based_on: a870bd9b
---
# CI 修复记录：QEMU smoke marker 与原生 ELF 入口栈对齐（2027-01-01）

> 现象：GitHub Actions `Build kernel + image` 在 `Smoke-test with QEMU (headless boot)` 步骤持续失败（推送提交检查显示叉）。
> 证据：`docs/status/evidence-ci-smoke-2027-01-01/`。

## 1. 第一层：smoke 等待的 marker 过时

- `tools/ci/qemu_smoke.py` 默认 marker 仍是旧桌面 `[DESKTOP64] Hepu Desktop started via desk_registry`；当前桌面已迁到 ring3 `udesk`，实际输出为 `[UDESK] main loop alive, input active`。
- 已改为当前 marker（提交 `a870bd9b`），本地 QEMU 6.2 对干净构建镜像 smoke PASS。

## 2. 第二层：CI 新编译器生成的原生 ELF 用户态 #GP(0)

- 更新 marker 后 CI 仍失败，artifact 的串口日志显示 `sec_test.elf`、`ps.elf`、`udesk64.elf` 都在用户态触发 `EXCEPTION vector=0xD error=0x0`；反汇编均为对齐 SSE 存储 `movaps`（如 udesk `0x4003A1C0: movaps %xmm0,(%rax)`），目标是未 16 字节对齐的栈地址；随后桌面回退文本模式，marker 不出现。
- 根因：Hepu 原生 ELF 的 `_start` 按普通 C 函数编译，没有 crt 入口再做栈对齐，编译器按 SysV 约定假定函数入口 `RSP ≡ 8 (mod 16)`；但 `USER_INIT_RSP` 为 `USER_STACK_TOP - 0x1000`（16 对齐，≡0），`sec_test` 的 `_start` 现场初始 RSP 即为 `0x6FFFF000`。较新 GCC 在 `_start`/调用链里生成 `movaps` 写局部栈时，0 对齐入口经 `push`/`sub` 后正好落成 8 字节对齐 → `#GP(0)`。本地 GCC 11 构建的二进制碰巧未在该路径生成对齐 SSE 写，因此本地未复现。
- 修复：`kernel/arch/x86_64/user_process.c` 的 `USER_INIT_RSP` 改为 `USER_STACK_TOP - 0x1000 + 8`，让原生 ELF 入口栈满足 `≡ 8 (mod 16)`。Linux 兼容进程的初始栈仍由 `user_stack64.c` 独立构建并已对齐，不受影响。

## 3. 验证

- 用 CI artifact 镜像（含 CI 构建的 `sec_test/ps/udesk64` 等用户态 ELF）替换本地重编内核后跑 `qemu_smoke.py`：`SMOKE PASS: marker seen: [UDESK] main loop alive, input active`，串口不再出现 `vector=0xD`，udesk 正常进入主循环。
- `gate64.py --mode shell --smp 2` PASS；`gate64.py --mode desktop --smp 2` PASS。
- 范围：仅调整原生进程初始用户栈偏移；不改 Linux 兼容初始栈布局、不触碰未提交 WIP。
