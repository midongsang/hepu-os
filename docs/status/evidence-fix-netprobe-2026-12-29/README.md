---
title: "修复证据：OPEN-NET-PROBE-01 移除默认路径固定 TCP 探测与 3 秒忙等（2026-12-29）"
status: active
sys_version: 0.69.1
updated: 2026-12-29
owner: status
source_of_truth: kernel/arch/x86_64/net64.c, docs/status/SYSTEM_TOOLS.md
---

# 修复证据：`OPEN-NET-PROBE-01`（P3，DHCP 绑定后固定探测 10.0.2.2:8081 并忙等）

## 1. 问题与根因

- `HEAD` 的 `net64_postup_probe()` 在 DHCP `BOUND` 首次调用时，除发送非阻塞 ICMP echo 网关外，还无条件对 QEMU slirp 宿主 `10.0.2.2:8081` 发起 `tcp64_connect()`，随后在 `rtc64_get_timestamp() - t0 < 3` 内循环 `net64_poll()` + `volatile` 空转最多 3 秒。
- 根因是开发期串口取证 TCP 探针留在生产网络路径且硬编码 slirp 地址；真实网络 10.0.2.2 不可达时会阻塞 DHCP 绑定后首次轮询最长 3 秒；`docs/status/SYSTEM_TOOLS.md` 只描述 ICMP 网关探测，文档与源码漂移。

## 2. 修复内容

- `kernel/arch/x86_64/net64.c`：`net64_postup_probe()` 默认路径只保留一次性非阻塞 `icmp64_ping(gw)`（只发 echo request，不等待回复；`gw==0` 则不发）；原 `tcp64_connect(0x0A000202,8081,20000)`、`[NET64] Probe: TCP connect ...` 日志、`rtc64_get_timestamp()` 3 秒循环、`net64_poll()` 忙等与 `tcp64_close()` 整段移入 `#ifdef HEPU_NET_DEBUG_PROBE`，默认构建不定义该宏，不参与编译。
- `docs/status/SYSTEM_TOOLS.md`：校对注记与 `ping` 行同步为“DHCP 入网后只发非阻塞 ICMP echo 网关（`net64.c:66-82`）；原固定 TCP `10.0.2.2:8081`/3 秒忙等移入显式开发开关 `HEPU_NET_DEBUG_PROBE`，默认关闭”。
- 未新增运行时开关/参数，未改 DHCP 状态机、TCP 栈或其他网络路径；未触碰 drvupd WIP。

## 3. 验证

- 干净副本构建（`git archive HEAD`）：
  - 修复版默认宏关闭：64 位内核 `rc=0`、26 warnings/0 errors、`hepu-kernel64.bin` 1,065,656 B（md5 `a592d6cc3e45fe3c7c027d3531abd5dc`）；用户态 `rc=0`、3 warnings/0 errors；gnu-efi/hepboot UEFI `rc=0`。
  - 未修对照 HEAD：64 位内核 `rc=0`、26 warnings/0 errors、1,065,912 B（md5 `d68bcc94a37f80e7ba7a9a8881abb876`）。
  - 显式 `-DHEPU_NET_DEBUG_PROBE` 临时副本构建：`rc=0`、26 warnings/0 errors、1,065,912 B（md5 `2a3fa9c19cc01fe9047e2b12862445af`），证明开发分支仍可编译并保留 TCP 取证。
- 二进制/反汇编对照（`binary-check.txt`、`disasm-*.txt`）：
  - 字符串 `[NET64] Probe: TCP connect`：修复版 0 次，未修对照 2 次（`... to 10.0.2.2:8081` 与 `... sock=`），显式开发宏版 2 次；`[NET64] Probe: ICMP echo` 三版各 1 次。
  - `net64_postup_probe` 反汇编调用：修复版仅 7 个 call（`dhcp64_is_bound`、`eth64_get_gateway`、3×`vga_puts`、`icmp64_ping`、`__stack_chk_fail`）；未修对照 21 个（额外 `tcp64_connect`、`rtc64_get_timestamp`×2、`net64_poll`、`tcp64_get_state`×2、`tcp64_close`）。
- QEMU/OVMF 1024MB SMP2 `-nic none` 冒烟：修复版与未修对照均启动到 shell 并执行 `/bin/netprobe_boot_probe.elf`（临时夹具，未入产品）输出 `[NETPROBE-BOOT] RESULT: PASS`、退出码 0、0 fault，见 `serial-fix.txt`/`serial-prefix.txt`。
- 边界：按 QEMU 安全红线使用 `-nic none`，无法在运行态触发 DHCP BOUND，因此未做“真实 slirp/真实网络下绑定后耗时”的运行时对照；本项通过默认构建二进制字符串消失与函数调用图裁剪证明忙等路径已从产品构建移除，并验证显式开发宏仍可编译。

## 4. 证据文件

- `netprobe-fix.diff`：`HEAD` 到修复版本的 `net64.c`/`SYSTEM_TOOLS.md` 差异。
- `build-summary.txt`、`binary-check.txt`、`disasm-fixed.txt`、`disasm-prefix.txt`、`disasm-debug.txt`：构建/镜像/字符串与反汇编证据。
- `serial-fix.txt` / `serial-prefix.txt`：QEMU/OVMF SMP2 `-nic none` 启动冒烟串口（CR/控制字符已清洗）。
- `run_probe.py`、`netprobe_boot_probe.c`：启动冒烟取证脚本与临时探针。

## 5. 状态与边界

- `OPEN-NET-PROBE-01` 已关闭（P3）；关闭后 2026-12-28 分区实际余 0 个 P1/P2 + 5 个 P3（含 1 个 drvupd WIP 旁路项 `OPEN-HYG-STATIC-DRVUPD-01`）。
- 未改 QEMU `-nic none` 安全红线；显式 `-DHEPU_NET_DEBUG_PROBE` 仅用于受控开发构建，仍不得在生产/真实网络路径启用固定 slirp 探测；未跑 32 位/真机/未 push。
