---
title: 32 位 kheap 主链审计与 24MB 兜底池移除
status: verified-qemu
sys_version: 0.63.0
updated: 2026-11-30
owner: status
source_of_truth: code
supersedes: null
---

# 结论

32 位 kheap 主链当前没有可复现的结构损坏。桌面初始化完成后的审计显示
节点地址连续、`magic` 全部正确、`prev` 链一致、链尾正好落在 `heap_end`，
并且始终有一个可分配的大空闲块：

| 环境 | 堆范围 | 节点 | 空闲块 | `maxfree` | 审计结果 |
|---|---|---|---|---|---|
| `-m 1024` 带盘、纯 PS/2 桌面 | 64MB（`0x049F9000`–`0x089F9000`） | 12（11 used + 1 free） | 1 | ≈61.4MB（`0x03AB26B8`） | `lastend=heap_end`、`bad=0` |
| `-m 256` 无盘冒烟 | 48MB（`0x049F9000`–`0x079F9000`） | 11（10 used + 1 free） | 1 | ≈42.8MB（`0x02AB36F8`） | `lastend=heap_end`、`bad=0` |

历史注释里的“只维护 9 个节点、`maxfree=0`、链尾停在 `heap_start+103KB`”在本轮
两种内存档、带盘/无盘、锁屏解锁 + Settings + 终端 + IME 的完整链路中均未复现。
本轮不再把它记作“主链已损坏”；能确定的是旧现象与早期的堆耗尽/越界写以及
24MB `kf_pool` 兜底池紧邻 kheap 全局变量的布局敏感有关，OBS-08 的野指针写入源
仍未指名。

# 代码改动

| 文件 | 改动 |
|---|---|
| `kernel/mm/kheap.c` | 删除 32 位 24MB `kf_pool` 静态 bump 兜底与 `kmalloc` 回退路径；`kfree` 不再识别 `KF_POOL_MAGIC`。`kmalloc` 失败时走原有 OOM 诊断，不再静默从第二分配器取块 |
| `kernel/mm/kheap.c` | `kheap_init()` 与 `split_block()` 显式初始化块头 `reserved=0`，避免 `kfree` 的对齐指针启发式把未初始化的旧内存当成 raw 指针 |
| `kernel/mm/kheap.c` | 新增 `kheap_audit(tag)`：遍历主链，校验节点地址、`magic`、`size` 边界、`prev` 链，打印节点分布与 `maxfree/lastend/bad` |
| `kernel/arch/x86_64/hpdesk.c` | 32 位 `hpdesk_init()` 结束时调用一次 `kheap_audit("after-hpdesk-init")`，作为回归健康检查 |
| `kernel/include/kheap.h` | 导出 `kheap_audit()` |

`kheap_audit` 只读遍历，不修改堆；用于回归和后续定位。64 位使用独立
`kernel/arch/x86_64/kheap64.c`，不受本轮影响。

# 证据

`audit-1g.txt`（1GB 内存、带盘、纯 PS/2）：

```
[KHEAP-AUDIT] after-hpdesk-init start=0x049F9000 end=0x089F9000 used=0x0054D930
  node[0x00000000] ... size=0x00001000 used=0x00000001 ...
  ...
  node[0x0000000B] addr=0x04F46930 size=0x03AB26B8 used=0x00000000 next=0x00000000
[KHEAP-AUDIT] nodes=0x0000000C used=0x0000000B free=0x00000001 maxfree=0x03AB26B8 lastend=0x089F9000 bad=0x00000000
```

`audit-256m.txt`（256MB、无盘冒烟）：

```
[KHEAP-AUDIT] after-hpdesk-init start=0x049F9000 end=0x079F9000 used=0x0054C8F0
  ...
  node[0x0000000A] addr=0x04F458F0 size=0x02AB36F8 used=0x00000000 next=0x00000000
[KHEAP-AUDIT] nodes=0x0000000B used=0x0000000A free=0x00000001 maxfree=0x02AB36F8 lastend=0x079F9000 bad=0x00000000
```

功能回归：

- `state-ps2.txt`：`PS2_KBD=1 PS2_MOUSE=1 BOOT32=1 DESKTOP=1 UNLOCK=1 WRONG_REJECT=1 SETTINGS_NAV=1 LANG_TOGGLE=1 NAV_PANEL=1 NAV_INPUT=1 NAV_SYSTEM_R3=1 TERMINAL=1 IME_TOGGLE=1 IME_ZH=1 COMMITTED=1 POOL_FULL=0`；`CRASH_COUNT=2` 是正常 `[FRAME]` 用户态帧，不是 GPF。
- `state-auth.txt`：`BOOT32=1 WRONG_REJECT=1 UNLOCK=1 ACCT_MODE=1 ACCT_SAVE=1 BOOT2=1 OLD_REJECT=1 NEW_ACCEPT=1`。
- `state-64.txt`：64 位 `AUTH_BRANCH=configured`、`EMPTY_ENTER=FAILED`、`ACCOUNT_LOADED=1`、`LOGIN_PAGE=1`、`DESKTOP_MARKER=1`、`DESKTOP_FRAMES=4`。
- 无盘 256MB 冒烟：`serial=1 initrd=1 net=1 desk=1 fault=0 bound=1 lines=813` PASS；串口无 `KHEAP-OOM`。

原始串口：`serial-ps2-1g.txt`、`serial-256m.txt`。完整证据目录：
`/home/user/Doubao/chats/38452875115179010/evidence-kheap-2026-11-30/`。

# 复现

```bash
cd hepu-os
HEPU_EV=/home/user/Doubao/chats/38452875115179010/evidence-kheap-2026-11-30 \
HEPU_MAKE_JOB=1 bash tools/regress/build_all.sh

HEPU_EV=/home/user/Doubao/chats/38452875115179010/evidence-kheap-2026-11-30 \
HEPU_VNC=5903 HEPU_MAKE_JOB=1 bash tools/regress/boot32_ps2.sh
```

无盘 256MB 冒烟：

```bash
bash tools/regress32.sh
grep -a "KHEAP-AUDIT" /home/user/Doubao/chats/38452875115179010/.toolchain/run/ser32.log
```

# 边界与未闭环

- 仅 QEMU 合成环境，不代表真机已验证。
- 本轮证明“当前主链可用、兜底未参与”，不证明 OBS-08 的野指针写入源已定位；
  `vfs_node` magic/地址闸仍是止损，不是根因修复。
- 删除 24MB 兜底后，32 位堆只依赖主链；若后续出现真实 OOM，会按原有
  `[KHEAP-OOM]` 诊断失败，而不是从兜底池静默续命。
- 32 位 `kheap` 与 64 位 `kheap64` 仍是两套实现；统一分配器未在本轮展开。
