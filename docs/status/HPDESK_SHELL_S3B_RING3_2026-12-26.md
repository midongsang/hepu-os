---
title: "hpdesk 能力迁入 S3b（切片 1）：锁屏 + 口令登录 + 内核账户校验 ABI"
status: active
sys_version: 0.69.1
updated: 2026-12-26
owner: status
source_of_truth: docs/planning/DESKTOP_APPEARANCE_MIGRATION_2026-12-26.md
---
# hpdesk 迁入 S3b 切片 1：锁屏 / 登录 / 账户校验（2026-12-26）

> 范围：64 位 ring3 唯一桌面 `/bin/udesk64.elf` 与 64 位内核新增账户 ABI。承接 S3d-1。`hpdesk.c` 保留为基线，32/64 内核不合并。本切片只交付「锁屏 + 口令登录 + `SYS_AUTH`」；OOBE 图形向导、Settings Accounts 后端、账户切换、中文/CJK 与 IME 仍在 S3b 后续切片，不计为完成。

## 1. 内核 ABI：`SYS_AUTH = 265`

- 新增 `kernel/include/hepu_auth.h`（`HEPU_AUTH_ABI=1`，状态/校验/创建三命令，`ROLE_NONE/NORMAL/DEVELOPER=0/1/2`），`SYS_MAX` 266，`syscall_num_check.h` 同步。
- `syscall64_full.c` 的 `wrap_auth` 仅允许 exe 为 `/bin/udesk64.elf` 的进程调用校验/创建；STATUS 任意 ring3 只读：
  - `CMD_STATUS(0)`：返回 `configured/user/role`（复用内核 `auth64` 现有状态，避免 ring3 直接读 `/account.conf` 与内核缓存不一致）。
  - `CMD_VERIFY(1)`：`copy_from_user` 最多 55 字节口令 → `auth64_verify_password()`，串口 `[AUTH] desktop verify ok=0/1`。
  - `CMD_CREATE(2)`：校验 ABI/角色/长度 → `auth64_create_account()`，成功写 `/system.conf`（`oobe_done=1 / lang=en / utc_offset_min=480`）、`/lang.conf=en` 并 `rtc64_set_utc_offset_min(480)`（为 OOBE GUI 切片预置；本切片未接 GUI）。不新造明文口令存储格式。

## 2. desk_shell：锁屏与登录

- 电源菜单扩为 4 项：`LOCK SCREEN / EXIT DESKTOP / REBOOT / SHUT DOWN`（危险色仅最后一项）。
- 锁屏进入流程：点击 LOCK SCREEN 关闭浮层并进入锁定；**先在下一帧重画干净桌面（隐藏桌面大时钟与通知 toast、无电源菜单）后再采样 `g_surf` 到 256×192 快照**，以消除上一帧浮层/提示条残影和两个时钟叠加（对齐 hpdesk `g_snapshot_hide_clock` 做法）。这修复了首轮实拍中锁屏快照带电源菜单残影、桌面旧时钟叠在左侧的问题。
- 锁屏状态 1：快照 1/4 降采样 + `#1E2422` 58% 暗玻璃；居中 `HEPU`、大时钟、日期、`CLICK OR PRESS ENTER TO SIGN IN`、左下 `HEPU OS 0.69.3`。点击/Enter/Space/Esc 进入登录。
- 登录状态 2：居中 440×360 暗卡、圆头像、用户名、密码框（32..126 可打印 ASCII、最多 55 字节、Backspace 删除）、`INCORRECT PASSWORD` 错误态、`SIGN IN` 按钮（鼠标/Enter）；Esc 返回锁屏。锁定期间键盘/鼠标事件在 `handle_input` 最前独占拦截，不透传桌面/应用。
- 未配置账户（`auth status=none`）时点击/Enter 直接解锁；已配置账户必须经 `SYS_AUTH VERIFY` 正确口令才解锁。解锁后恢复桌面、时钟与 toast。
- 启动日志新增 `[DESK-SHELL] auth status=configured|none user=... role=...`；锁屏时序日志 `[LOCK] state: ...` / `snapshot captured ok` / `auth failed` / `auth ok`。

## 3. QEMU 验证（1024×768，SMP2）

测试镜像 `/tmp/s3e/s3e.img`：在保留的 `rootfs.ext2` 中用 `debugfs` 写入 `/account.conf`（`user=hepu role=2 hash=sha256(hepu1234)`）再 `dd` 回 `EXT2_LBA=13000`；另用同法 `rm /account.conf` 的 `s3e_none.img` 验证未配置账户路径。

| 场景 | 结果 | 证据 |
|---|---|---|
| 配置账户启动 | `[DESK-SHELL] auth status=configured user=hepu role=2` | `serial-auth-tail.txt`、`01-desktop.png` |
| 电源菜单 4 项 | LOCK SCREEN / EXIT DESKTOP / REBOOT / SHUT DOWN | `02-power-menu.png` |
| LOCK SCREEN 锁屏快照 | 干净暗玻璃快照、单时钟、无菜单/toast/旧钟残影 | `03-lock-screen.png` |
| 进入登录卡片 | 头像 `H`、用户名 `hepu`、密码框、SIGN IN | `04-login.png` |
| 错误口令 `bad` | `[AUTH] desktop verify ok=0` + `auth failed`；红框 `INCORRECT PASSWORD` 并清空输入 | `05-login-typed-bad.png`、`06-login-error.png` |
| 正确口令 `hepu1234` | `verify ok=1` + `auth ok user=hepu (owner)` → 解锁回桌面 | `07-login-typed-ok.png`、`08-unlocked.png`、`serial-auth-tail.txt` |
| 未配置账户镜像 | `auth status=none`；锁屏点击直接解锁（`no password`） | `01-lock-none.png`、`02-unlocked-none.png`、`serial-noaccount-tail.txt` |
| `gate64.py --mode desktop --smp 2` | PASS | `gate64-desktop-smp2.txt` |
| `gate64.py --mode shell --smp 2` | PASS | `gate64-shell-smp2.txt` |

- 证据目录：`docs/status/evidence-hpdesk-shell-s3b-2026-12-26/`（10 张截图 + 2 份门禁日志 + 2 份串口尾）。展示图：`docs/assets/desktop-s3b-power-menu-2026-12-26.png`、`desktop-s3b-lock-2026-12-26.png`、`desktop-s3b-login-2026-12-26.png`、`desktop-s3b-login-error-2026-12-26.png`。
- 全程无 `EXCEPTION` / `PANIC` / `STACK SMASH`。

## 4. 边界与下一片

- 已完成：锁屏快照/时钟、明文口令校验（内核 `auth64` 哈希）、错误拒绝、无账户直通、电源菜单 LOCK SCREEN、`SYS_AUTH` 状态/校验/创建 ABI。
- 未完成（仍属 S3b，不宣称完成）：
  1. 图形 OOBE 首启向导（`auth status=none` 时展示语言/时区/账户类型/管理员口令/用户名/密码确认/欢迎；文本 `oobe64.c` 继续作无图形兜底）。
  2. Settings `Accounts` 页接真实后端（改密/角色查询 ABI、当前用户/角色展示）。
  3. 账户切换（内核 `auth64_session_set/clear` 已有，缺 ring3 ABI 与桌面账户列表/切换 UI）。
  4. 中文字体子集、English/中文语言切换与 CJK 标签。
  5. IME 模式/候选/词频与 Settings `Input` 页后端。
  6. 解锁淡出动画与更精细背景模糊（当前为降采样暗玻璃快照，无动画）。
- 既有 P2 开放项保持不变（`OPEN-DESK-S3A-BACKEND-01`、`OPEN-DESK-FILETIME-01`、`OPEN-DESK-TZ-01` 等）。
