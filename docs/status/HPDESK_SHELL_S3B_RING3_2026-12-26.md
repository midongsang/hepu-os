---
title: "hpdesk 能力迁入 S3b（切片 1）：纸面锁屏 + 登录页 + 内核账户校验 ABI"
status: active
sys_version: 0.69.1
updated: 2026-12-26
owner: status
source_of_truth: docs/planning/DESKTOP_APPEARANCE_MIGRATION_2026-12-26.md
---
# hpdesk 迁入 S3b 切片 1：锁屏 / 登录 / 账户校验（2026-12-26）

> 范围：64 位 ring3 唯一桌面 `/bin/udesk64.elf` 与 64 位内核新增账户 ABI。承接 S3d-1。`hpdesk.c` 保留为基线，32/64 内核不合并。本切片交付「纸面锁屏 + 纸面登录页 + 虚拟键盘/电源按钮 + `SYS_AUTH`」；图形 OOBE、Settings Accounts 后端、账户切换、中文/CJK 与 IME 仍在 S3b 后续切片，不计为完成。
> **后续更新（2026-12-27）**：S3b 切片 2 已完成图形 OOBE 首启向导并升级 `HEPU_AUTH_ABI=2`（创建账户接收 lang/utc_offset_min 并启动恢复偏移），见 [S3b2 状态](HPDESK_SHELL_S3B2_OOBE_RING3_2026-12-27.md)；S3b 切片 3 已完成 Settings Accounts 真实后端与锁屏登录账户切换并升级 `HEPU_AUTH_ABI=3`，见 [S3b3 状态](HPDESK_SHELL_S3B3_ACCOUNTS_RING3_2026-12-27.md)。本文切片 1 的 ABI=1 描述保留为当时记录。

## 1. 视觉修正（按 hpdesk 0.69.3 官方锁屏/登录实拍）

首版误把 hpdesk「从运行中桌面再次锁屏」的桌面快照暗玻璃分支当作默认，还套了居中深色卡片和 `SIGN IN` 文案，用户反馈“不知道还以为是登录”。已按 `docs/assets/lock-screen-0.69.3-2026-12-19.png`、`login-screen-0.69.3-2026-12-19.png` 对照重做：

- **锁屏（状态 1）**：全屏纸面 `#DADAD2`，无卡片/输入框/按钮；只有居中 `HEPU` 字标（15px）、大时钟（64px，`#3D3226`）、日期（20px，`#C9A96E`）、底部居中提示 `CLICK ANY ACTION TO UNLOCK`（未配置账户为 `CLICK ANY ACTION TO ENTER DESKTOP`，14px `#8A7A66`）、左下 `HEPU OS 0.69.3`（11px）。不采用桌面快照/暗玻璃遮罩，避免看起来像登录弹层。
- **登录页（状态 2）**：同一纸面背景、无外层卡片；`HEPU` 小字标、96px 圆形强调色头像 + `H`（`#33524E`）、用户名 `hepu`（20px）、240×36 圆角输入框（暖纸底 + 金色边、密码圆点）、`Unlock` 按钮（100×32 强调色）、`ESC to lock`、错误提示 `Wrong password, please try again`（`#CC4444`）、左下版本号。
- **右下角 VKB / PWR**：`VKB` 88×34 浅色按钮展开 640px 宽四行虚拟键盘（数字/qwerty/asdfghjkl/zxcvbnm + DEL，可点击输入口令，最多 55 字节）；`PWR` 88×34 深红按钮触发 `SYS_POWER_ACTION` 关机。键盘输入与虚拟键盘共用同一口令缓冲，错误后清空并保留提示。

## 2. 内核 ABI：`SYS_AUTH = 265`

- 新增 `kernel/include/hepu_auth.h`（`HEPU_AUTH_ABI=1`，状态/校验/创建三命令，`ROLE_NONE/NORMAL/DEVELOPER=0/1/2`），`SYS_MAX` 266，`syscall_num_check.h` 同步。
- `syscall64_full.c` 的 `wrap_auth` 仅允许 exe 为 `/bin/udesk64.elf` 的进程调用校验/创建；STATUS 任意 ring3 只读：
  - `CMD_STATUS(0)`：返回 `configured/user/role`（复用内核 `auth64` 现有状态，避免 ring3 直接读 `/account.conf` 与内核缓存不一致）。
  - `CMD_VERIFY(1)`：`copy_from_user` 最多 55 字节口令 → `auth64_verify_password()`，串口 `[AUTH] desktop verify ok=0/1`。
  - `CMD_CREATE(2)`：校验 ABI/角色/长度 → `auth64_create_account()`，成功写 `/system.conf`（`oobe_done=1 / lang=en / utc_offset_min=480`）、`/lang.conf=en` 并 `rtc64_set_utc_offset_min(480)`（为 OOBE GUI 切片预置；本切片未接 GUI）。不新造明文口令存储格式。

## 3. 交互

- 电源菜单 4 项：`LOCK SCREEN / EXIT DESKTOP / REBOOT / SHUT DOWN`（危险色仅最后一项）。
- 锁定期间键盘/鼠标在 `handle_input` 最前独占拦截；锁屏点击/Enter/Space/Esc 进入登录页；登录页 Esc 返回锁屏、Enter 或点击 `Unlock` 提交、Backspace 删除；锁定状态日志 `[LOCK] state: desktop -> lock (paper)` / `lock -> login (click|key)` / `auth failed` / `auth ok` / `login -> desktop (unlocked)`。
- 未配置账户（`auth status=none`）时点击/Enter 直接解锁；已配置账户必须经 `SYS_AUTH VERIFY` 正确口令才解锁。

## 4. QEMU 验证（1024×768，SMP2）

测试镜像 `/tmp/s3e/s3e.img`：在保留的 `rootfs.ext2` 中用 `debugfs` 写入 `/account.conf`（`user=hepu role=2 hash=sha256(hepu1234)`）再 `dd` 回 `EXT2_LBA=13000`；另用同法 `rm /account.conf` 的 `s3e_none.img` 验证未配置账户路径。

| 场景 | 结果 | 证据 |
|---|---|---|
| 配置账户启动 | `[DESK-SHELL] auth status=configured user=hepu role=2` | `serial-auth-tail.txt`、`01-desktop.png` |
| 电源菜单 4 项 | LOCK SCREEN / EXIT DESKTOP / REBOOT / SHUT DOWN | `02-power-menu.png` |
| 纸面锁屏 | 全屏 `#DADAD2`、单时钟、无卡片、`CLICK ANY ACTION TO UNLOCK` | `03-lock-screen.png` |
| 纸面登录页 | 头像 `H`、用户名 `hepu`、输入框、Unlock、ESC to lock、VKB/PWR | `04-login.png` |
| 错误口令 `bad` | `[AUTH] desktop verify ok=0` + `auth failed`；红字 `Wrong password, please try again` 并清空 | `05-login-typed-bad.png`、`06-login-error.png` |
| 正确口令 `hepu1234` | `verify ok=1` + `auth ok user=hepu (owner)` → 解锁回桌面 | `07-login-typed-ok.png`、`08-unlocked.png` |
| 虚拟键盘输入 | 展开 VKB，点击键入 `hepu1234`，点击 `Unlock` → `verify ok=1` 解锁 | `09-vkb.png`、`10-vkb-typed.png`、`11-vkb-unlocked.png` |
| 未配置账户镜像 | `auth status=none`；锁屏点击直接解锁（`no password`） | `01-lock-none.png`、`02-unlocked-none.png`、`serial-noaccount-tail.txt` |
| `gate64.py --mode desktop --smp 2` | PASS | `gate64-desktop-smp2.txt` |
| `gate64.py --mode shell --smp 2` | PASS | `gate64-shell-smp2.txt` |

- 证据目录：`docs/status/evidence-hpdesk-shell-s3b-2026-12-26/`（11 张配置账户截图 + 2 张无账户截图 + 2 份门禁日志 + 2 份串口尾）。展示图：`docs/assets/desktop-s3b-power-menu-2026-12-26.png`、`desktop-s3b-lock-2026-12-26.png`、`desktop-s3b-login-2026-12-26.png`、`desktop-s3b-login-error-2026-12-26.png`、`desktop-s3b-login-vkb-2026-12-26.png`。
- 全程无 `EXCEPTION` / `PANIC` / `STACK SMASH`。

## 5. 边界与下一片

- 已完成：纸面锁屏、纸面登录页、虚拟键盘、电源按钮、明文口令校验（内核 `auth64` 哈希）、错误拒绝、无账户直通、电源菜单 LOCK SCREEN、`SYS_AUTH` 状态/校验/创建 ABI。
- 未完成（仍属 S3b，不宣称完成）：
  1. 图形 OOBE 首启向导（`auth status=none` 时展示语言/时区/账户类型/管理员口令/用户名/密码确认/欢迎；文本 `oobe64.c` 继续作无图形兜底）。
  2. Settings `Accounts` 页接真实后端（改密/角色查询 ABI、当前用户/角色展示）。
  3. 账户切换（内核 `auth64_session_set/clear` 已有，缺 ring3 ABI 与桌面账户列表/切换 UI；锁屏多账户列表/点击切换）。
  4. 中文字体子集、English/中文语言切换与 CJK 标签。
  5. IME 模式/候选/词频与 Settings `Input` 页后端。
  6. 锁屏揭示/解锁淡出动画（当前直接切换状态，无 320ms 溶解动画）。
- 既有 P2 开放项保持不变（`OPEN-DESK-S3A-BACKEND-01`、`OPEN-DESK-FILETIME-01`、`OPEN-DESK-TZ-01` 等）。
