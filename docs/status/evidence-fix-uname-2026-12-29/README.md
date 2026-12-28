---
title: "修复证据：OPEN-HYG-UNAME-01 newuname 调试日志噪声与忽略 copy_to_user 失败（2026-12-29）"
status: active
sys_version: 0.69.1
updated: 2026-12-29
owner: status
source_of_truth: kernel/arch/x86_64/syscall64_full.c
---

# 修复证据：`OPEN-HYG-UNAME-01`（P3，newuname 日志噪声且忽略 copy_to_user 失败）

## 1. 问题与根因

- `HEAD` 中 `syscall64_full.c` 的 `sys_newuname()` 每次调用先 `vga_puts("[UNAME buf=0x...")`，随后对 6 个 65 字节字段逐个调用 `copy_to_user` 但不检查返回值，最后固定返回 0。
- 后果：任何 `uname` 调用都向串口/VGA 打调试噪声；传入用户窗口内未映射地址（例如 `0x7F000000`）或跨用户窗口上界地址（例如 `0x7FFFFFF0`）时，内核仍返回成功，用户缓冲区未完整写入，违反 syscall EFAULT 契约。
- 未修对照 QEMU/OVMF 实测：有效 `uname` 字段正确，但串口打印多次 `[UNAME buf=...]`；`bad-low` 返回 `-1` 而非 `-14`，`cross-end`/`unmapped` 均返回 `0`（`FAIL count=3`），见 `serial-prefix.txt`。

## 2. 修复内容

仅修改 `kernel/arch/x86_64/syscall64_full.c`（产品差异见 `syscall64-uname-fix.diff`，不含工作区 drvupd WIP）：

- 删除 `sys_newuname()` 每次调用的 `[UNAME buf=...]` 串口/VGA 打印。
- 在栈上构造完整 390 字节（6×65）`utsname` 缓冲：先清零，再按原字段值 `Linux`/`localhost`/`6.0.0`/`1`/`x86_64`/`*` 填充（仍限制每字段 ≤64 字节并保持 NUL 填充）。
- 先用 `hepu_is_user_address((uintptr_t)buf, sizeof(uts))` 校验整块用户地址窗口；随后单次 `copy_to_user(buf, uts, sizeof(uts))` 并检查返回值，任何校验/复制失败统一返回 `HEPU_EFAULT(-14)`；成功返回 0。
- 未改字段内容/顺序、未改其他 syscall、未触碰工作区 drvupd WIP。

## 3. 验证

- 基线 `abfed0fd` 干净 `git archive HEAD` 副本 `/tmp/hepu-uname-verify` 应用补丁：64 位内核 `rc=0`、26 warnings/0 errors、`hepu-kernel64.bin` 1,065,784 B（md5 `17d847d916fe036a74afa1d483e73655`）；用户态 `rc=0`、3 warnings/0 errors；gnu-efi/hepboot UEFI 均 `rc=0`。
- 临时探针 `uname_probe.c`（仅存在于 `/tmp` 验证树与镜像，**非产品提交**）QEMU/OVMF 1024MB SMP2 `-nic none`：
  - 有效缓冲返回 0，6 个字段分别精确等于预期字符串且字段内 NUL 填充正确；
  - `buf=0x1000`（窗口外低地址）、`buf=0x7FFFFFF0`（390 字节跨 `0x80000000` 上界）、`buf=0x7F000000`（窗口内未映射页）均返回 `-14`；
  - 串口无 `[UNAME buf=]` 调试噪声；`[UNAME-PROBE] RESULT: PASS`、退出码 0、0 fault。
- 负向对照：同一探针在干净重建的 `HEAD` 版 `syscall64_full.c` 对照内核（md5 `7ac2a73807e1acf24653232ff63b3f2c`）上输出 `bad-low rc=-1`、`cross-end rc=0`、`unmapped rc=0`、`[UNAME-PROBE] RESULT: FAIL count=3`，退出码 1、0 fault，见 `serial-prefix.txt`。

## 4. 证据文件

- `serial-fix.txt` / `serial-prefix.txt`：修复后与未修对照完整串口文本（CR/控制字符已清洗）。
- `run_probe.py`：QEMU/OVMF SMP2 启动、串口登录并执行 `/bin/uname_probe.elf` 的取证脚本（`UNAME_IMGDIR`/`UNAME_RUN`/`UNAME_EXPECT` 控制）。
- `uname_probe.c`：用户态 uname 字段/非法指针探针源码（临时夹具，未纳入产品代码）。
- `syscall64-uname-fix.diff`：`HEAD` 到修复版本的 `syscall64_full.c` 差异（不含工作区 drvupd WIP）。
- `build-summary.txt`：干净构建、镜像与两套 QEMU 运行摘要。

## 5. 状态与边界

- `OPEN-HYG-UNAME-01` 已关闭（P3）；关闭后 2026-12-28 分区实际余 0 个 P1/P2 + 10 个 P3（含 1 个 drvupd WIP 旁路项 `OPEN-HYG-STATIC-DRVUPD-01`）。
- 验证仅覆盖 64 位内核 QEMU/OVMF SMP2 和一个静态用户态探针：有效字段、窗口外低地址、跨窗口上界、窗口内未映射页及串口噪声；未测试其他 Linux ABI 兼容调用方、未跑 32 位内核、未上真机、未 push。
- 主工作区 `syscall64_full.c` 中用户未提交的 drvupd WIP 保持未暂存未提交。
