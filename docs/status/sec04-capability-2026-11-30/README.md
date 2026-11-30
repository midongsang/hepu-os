# SEC-04：每进程能力位与 64 位 capability 句柄统一（2026-11-30）

状态：**关闭（进程能力位 ↔ capability 进程句柄）**。门禁 `GATE: PASS`，64 位启动自测两条路径 PASS。

## 1. 目标

把 `HEPU_PROC_CAP_RAW_DISK / MKFS / REBOOT` 从“只有位图 + 授权 uid”推进为：

- 位图仍作为进程凭据策略；
- 每次授权必须在 `capability64` 中派生一个**进程主体句柄**；
- 句柄同时记录 `subject`（进程槽位）与授权时 `uid`；
- `syscall_priv_allowed()` 先查句柄，位图无句柄或 uid 不匹配即拒绝；
- setuid、fork、进程退出时释放/重绑句柄，避免跨 uid 或跨进程共享。

没有直接把 `capability_t.owner_domain_id` 改成 uid 主体：同域内不同进程会共享域句柄，无法表达“同一域里 A 有、B 没有”。因此新增独立的**进程主体句柄表**，与原有域句柄表并行、互不影响。

## 2. 代码改动

| 文件 | 改动 |
| --- | --- |
| `kernel/arch/x86_64/capability64.h` | 新增 `CAP64_PROC_SUBJECTS=16`；声明 `cap64_proc_derive/check/release` |
| `kernel/arch/x86_64/capability64.c` | 新增 `proc_handle_tables[16]`、`proc_handle_uid[16][8]`；`cap64_init` 清零；实现 derive（校验 active/revoked/subject/uid/rights 衰减）、check（active/uid/generation/rights）、release |
| `kernel/arch/x86_64/user_process.c` | `proc_cred_t` 增加 `cap_subject` 与 `cap_handles[3]`；新增 `cred_cap_bind/cred_cap_handles_release`；`cred_has_cap` 改为位图 + 句柄双校验；授权、init_slot、setuid、fork_prepare、fork_leave、release 全部接句柄生命周期；自测增加授权同路径与 uid 失效用例 |
| `kernel/arch/x86_64/syscall64_full.c` | `syscall_priv_allowed()` 先走 `user_process_cred_has_cap()`，安装器白名单降为兼容兜底 |

### 句柄主体分配

- 用户进程槽：`0..7`，与 `MAX_USER_PROCS` 对齐；
- fork 快照保留槽：`8..15`，按 child_idx 绑定；超过 8 个带能力 fork 时清空能力，避免共享父句柄表；
- `cap_subject=-1` 只用于内核根凭据及自测中的纯位图副本，不用于活用户进程。

### 权限映射

| 能力位 | 资源 ID | 派生 rights |
| --- | --- | --- |
| `RAW_DISK` | `0x100` | `READ|WRITE` |
| `MKFS` | `0x101` | `WRITE|EXECUTE` |
| `REBOOT` | `0x102` | `EXECUTE` |

能力对象由 kernel 域 mint，`base_rights=CAP_RIGHT_ALL`；每进程句柄只派生所需子集。

## 3. 验证

### 3.1 构建

`make -C kernel/arch/x86_64 -j8`：0 error，无新增 warning（`build64.txt`）。

### 3.2 64 位 QEMU 启动

命令：以 `/tmp/sec04-ev/build/hepu.img` 走 UEFI 菜单选 `1`，串口落 `boot64-serial.txt`。关键行：

```
[CAP64] Capability subsystem initialized
[CRED] selftest: grant-path cap bind PASS
[CRED] selftest: proc cap handle uid binding PASS
[CRED] selftest PASS (per-process cred + cap uid binding)
[DESKTOP64] Desktop running with mouse support
```

- `grant-path cap bind PASS`：走 `cred_cap_bind()`（授权同一条路径），位图能派生句柄且 `cred_has_cap` 放行；切 uid 后同一句柄拒绝。
- `proc cap handle uid binding PASS`：手工 mint→derive→check，换 uid 后 `cap64_proc_check` 拒绝。

### 3.3 门禁

`tools/gate.sh` 完整输出见 `gate-2026-11-30.txt`：

```
[1/6] 构建 32 位  ✓ 0 error
[2/6] 构建 64 位  ✓ 0 error
[3/6] VFS 跨启动  ✓ 写阶段 + 读阶段 PASS
[4/6] 带盘冒烟    ✓ p3-security: passed=2 failed=0 skipped=0
[5/6] kunit 连续 3 次 ✓ ALL PASS（每次 p3_skip=0）
[6/6] GATE: PASS
```

## 4. 边界（未宣称闭环）

- `capability_t` 对象 owner 仍是 domain，不是 uid 主体；本轮闭环的是“进程位图 → 进程句柄 + uid 绑定”，域级对象模型未改。
- 安装器白名单 `user_process_is_installer()` 仍保留为兼容兜底；正常路径先查 capability 句柄。彻底移除白名单需要安装器全部高危调用都走 capability 且验证无回归，留作后续。
- 本次验证是 QEMU 64 位启动，不等同于真机验证。
- fork 保留槽只有 8 个；带能力 fork 超过 8 个时按失败关闭清空能力，不扩容。

## 5. 文件

- `gate-2026-11-30.txt`：门禁完整输出；
- `boot64-serial.txt`：64 位 UEFI 启动完整串口；
- `build64.txt`：64 位构建日志。
