---
title: "修复证据：OPEN-FS-RENAME-01 ext2 rename 长 basename 栈溢出（2026-12-28）"
status: active
sys_version: 0.69.1
updated: 2026-12-28
owner: status
source_of_truth: kernel/arch/x86_64/ext2_64.c、kernel/arch/x86_64/syscall64_full.c
---

# 修复证据：`OPEN-FS-RENAME-01`（P1，ext2 rename 长 basename 栈溢出）

## 1. 问题与根因

- `ext2_64_rename_inner()`（`kernel/arch/x86_64/ext2_64.c`）原实现用 `strcpy(old_name, slash + 1)` / `strcpy(new_name, nslash + 1)` 写入 `char old_name[128]` / `char new_name[128]`，拷贝前没有 basename 或父路径长度检查；`sys_rename` 经 `copy_user_path(..., 256, ...)` 可传入最长 254 字节路径，因此 128–254 字节 basename 会写越 128B 栈缓冲（最大 127 字节越界）。
- 同文件 `ext2_create_file_owner()` 的 `dir_path[256]` / `file_name[256]` 也有未显式检查内部调用入参的同类风险（当前 syscall 层 256B 限制兜底，但内部调用无保证）。
- 运行时复核（未修内核）：200 字节旧 basename 的 `rename` 实际向 `old_name` 多写 73 字节，覆盖相邻 `new_name` 并使 `old_name` 丢失 NUL 终止（反汇编栈布局：`old_name@0x198`、`new_name@0x218`）；临时把 `sys_rename` 原始错误码透传后测得 ext2 返回 `-3`（旧条目未找到，源于 `strlen(old_name)` 被截成 138 与目录项 200 不匹配）；正常接口把非零统一映射为 `-1`，所以仅看用户返回值会误以为“被安全拒绝”。这证明越界写真实发生，且在不同编译器栈布局下会直接触发 STACK SMASH。

## 2. 修复内容（最小改动）

`kernel/arch/x86_64/ext2_64.c`：

- `ext2_64_rename_inner()`：先计算 `dl`/`old_base_len` 与 `ndl`/`new_base_len`，`old_base_len == 0 || >= sizeof(old_name)`、`dl >= sizeof(old_dir)`、新路径同理均返回 `-1`；通过后用 `memcpy` + NUL（不再 `strcpy`），全部使用 `sizeof` 而非硬编码 128/256。
- `ext2_create_file_owner()`：新增 `path` 非空判断、`dir_len >= sizeof(dir_path)`、`name_len == 0 || name_len >= sizeof(file_name)` 拒绝，并用 `memcpy` 替代无界拷贝。

未修改产品其他文件；未触碰工作区未提交的 drvupd WIP。

## 3. 验证（干净 HEAD 副本 + 同补丁）

- 构建：`git archive HEAD` 到 `/tmp/hepu-rename-verify`，只复制修复后的 `ext2_64.c`；`make -C kernel/arch/x86_64 -j2` rc=0、26 warnings/0 errors（与基线一致，`ext2_64.c` 无告警）、内核 `1,065,080 B`；`make -C user -j2` rc=0；`make -C tools/gnu-efi`、`make -C tools/hepboot/uefi` rc=0；`devrun/mkimg64.sh` 产出镜像，已核对镜像内 `KERNEL64.BIN` 与本次构建字节一致。
- 运行时探针：`rename_probe.elf`（源码 `rename_probe.c`）在 QEMU/OVMF 1024MB SMP2、无网卡下，经内核串口 shell `exec /bin/rename_probe.elf` 实跑，覆盖：
  1. 短 basename 正常 rename 成功并检查新旧路径存在性；
  2. 127 字节 basename（紧贴旧上限）成功；
  3. 200 字节旧 basename 拒绝（`-1`）、原文件保留、目标未创建；
  4. 200 字节新 basename 拒绝（`-1`）、原文件保留、目标未创建。
  串口输出 `[RENAME-PROBE] RESULT: PASS`；随后 `exec /bin/hello.elf` 回归成功；整份串口 0 次 `PANIC`/`STACK SMASH`/`EXCEPTION`。见 `serial-fix.txt`。
- 负向对照：同探针放到未修内核镜像上，临时透传原始错误码时输出 `DBG rename long-old rc=-3 oldex=1 newex=0`，证明未修路径的越界写导致状态判断不同于修复后的显式拒绝；见 `serial-prefix-dbg.txt`。

## 4. 证据文件

- `rename_probe.c` / `run_probe.py`：本次运行时探针源码与 QEMU 串口控制脚本（脚本内的宿主路径来自本轮环境，仅作复现参考）。
- `serial-fix.txt`：修复后完整串口日志（含探针 PASS 与 hello 回归）。
- `serial-prefix-dbg.txt`：修复前原始错误码对照串口日志（临时内核改动只存在于 `/tmp` 对照副本，未入仓）。
- `build-summary.txt`：构建警告/内核产物/镜像核对摘要。
- 运行环境：QEMU 6.2 TCG（`../.toolchain/pkg/root2/usr/bin/qemu-system-x86_64`）、OVMF 4M、1024MB、SMP2、`-nic none`、串口/监控走本机 unix socket；未起监听服务、未跑 32 位、未上真机。

## 5. 状态与边界

- `OPEN-FS-RENAME-01` 已关闭（P1）。保留的既有行为：basename 上限仍为 127 字节（与旧 `old_name[128]`/`new_name[128]` 及 link 路径一致）；若未来要支持 ext2 255 字节全范围文件名，应整体统一缓冲上限并补测试，不属于本次安全修复。
- 未对超过 127 字节的合法 ext2 长文件名做“支持”变更，仅拒绝并返回失败；`ext2_create_file_owner` 的 256B 上限保持原状。