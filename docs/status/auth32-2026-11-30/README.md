---
title: 32 位账户密码与锁屏真实校验（M8）
status: verified-qemu
sys_version: 0.63.0
updated: 2026-11-30
owner: status
source_of_truth: code
supersedes: null
---

# 结论

32 位桌面的锁屏/登录从“空校验直接放行”改为真实校验：

- 密码来源：`/account.conf` 的 `hash=<sha256 hex>`，与 64 位同格式。
- 校验路径：`auth64_verify_password()` → 32 位 `auth32_verify_password_for_uid()`。
- 错误口令被拒并留在登录页；正确口令进入桌面。
- Settings → Accounts → 修改密码会写回 `/account.conf`；`system_reset` 后旧口令被拒、新口令通过。
- 没有 `account.conf` 的旧镜像保持“无密码直进桌面”；`/system.conf lock=0` 仍可显式关闭锁屏。

本批只覆盖 32 位当前机主（uid 0）。32 位多用户/组模型仍属 `OPEN-08` 边界，未在本批扩展。

# 代码改动

| 文件 | 改动 |
|---|---|
| `kernel/arch/x86/sys_user.c` | 新增 `auth32_set_password_hash_for_uid()`，允许从 `account.conf` 直接灌入已算好的 SHA-256，避免把 hex 当明文二次哈希；新增 `auth32_has_password_for_uid()`，非当前 uid 未设密码时拒绝而非放行 |
| `kernel/arch/x86/auth64_compat32.c` | 实现 `auth64_init()`、`/account.conf` 读取/解析/写入、hex 解码、`auth64_is_configured()` 基于 hash 判断、`auth64_create_account()` 允许当前机主改密；修掉 `parse_line()` 不截断换行导致用户名/角色/hash 串行的缺陷 |
| `kernel/arch/x86/login.c` | `login_authenticate()`、`login_unlock_screen()` 接真实校验；无 account 时保留旧行为 |
| `kernel/arch/x86/multi_user.c` | `mu_private_unlock()` 接同一校验口径 |
| `kernel/arch/x86/init_sequence.c` | APPS 阶段调用 `auth64_init()` |
| `kernel/arch/x86_64/hpdesk.c` | 32 位 `lock_cfg_disabled()` 改为“有密码才默认锁屏 + `lock=0` 可关”；`hs_login_submit()` 32 位分支走 `auth64_verify_password()`；32 位 Settings 点击路由补 Accounts 改密按钮；新增 `hpdesk32_account_key()` 消费改密输入；补串口判据 |
| `kernel/arch/x86/s1_terminal32.c` | 终端消费按键前先让 `hpdesk32_account_key()` 接管账户改密输入 |
| `tools/regress/boot32_auth.sh` | 新增账户闭环脚本：锁屏错误/正确口令、Accounts 改密、写盘、`system_reset` 后旧拒新过 |
| `tools/regress/boot32_ps2.sh` | 32 位已配置密码时先解锁再跑原有 PS/2 桌面回归；补锁屏/错误提示/解锁桌面截图和 `UNLOCK/WRONG_REJECT` 判据 |

# 证据

`boot32_auth.sh` 最终状态（`state.txt`）：

```
BOOT32=1
WRONG_REJECT=1
UNLOCK=1
ACCT_MODE=1
ACCT_SAVE=1
BOOT2=1
OLD_REJECT=1
NEW_ACCEPT=1
```

关键判据：

| 判据 | 串口/截图 |
|---|---|
| 32 位锁屏出现 | `[LOCK] booting to lock screen (32-bit)`；`01-lock.png` |
| 错误口令被拒 | `[LOCK] login: auth failed (32-bit)`；`02-login-error.png` |
| 正确口令解锁 | `[LOCK] auth ok (32-bit), starting unlock fade`；`03-desktop.png` |
| Accounts 页与改密入口 | `[SETTINGS32] nav page=0x5`、`[ACCT32] password input mode on`；`04-accounts.png`、`05-password-input.png` |
| 改密写盘 | `[AUTH32] account.conf saved`、`[ACCT32] password updated`；`06-password-saved.png` |
| 重启后旧口令被拒 | 第二次 `[LOCK] login: auth failed (32-bit)`；`07-reboot-old-rejected.png` |
| 重启后新口令通过 | 第二次 `[LOCK] auth ok (32-bit), starting unlock fade`；`08-reboot-new-accepted.png`（淡出帧，串口为接受判据） |

原始串口摘录见 `serial-auth.txt`；完整串口/镜像在外部证据目录
`/home/user/Doubao/chats/38452875115179010/evidence-auth32-2026-11-30/auth-32/`。

# 复现

```bash
cd hepu-os
HEPU_EV=/home/user/Doubao/chats/38452875115179010/evidence-auth32-2026-11-30 \
HEPU_VNC=5904 HEPU_MAKE_JOB=1 \
bash tools/regress/build_all.sh

HEPU_EV=/home/user/Doubao/chats/38452875115179010/evidence-auth32-2026-11-30 \
HEPU_VNC=5904 HEPU_MAKE_JOB=1 \
bash tools/regress/boot32_auth.sh
```

PS/2 桌面回归（会自动完成锁屏解锁）：

```bash
HEPU_EV=/home/user/Doubao/chats/38452875115179010/evidence-auth32-2026-11-30 \
HEPU_VNC=5903 HEPU_MAKE_JOB=1 \
bash tools/regress/boot32_ps2.sh
```

最终复跑 `ps2-state.txt`：`PS2_KBD=1`、`PS2_MOUSE=1`、`WRONG_REJECT=1`、`UNLOCK=1`、
`SETTINGS_NAV=1`、`LANG_TOGGLE=1`、`NAV_INPUT=1`、`NAV_SYSTEM_R3=1`、`TERMINAL=1`、
`IME_TOGGLE=1`、`IME_ZH=1`、`COMMITTED=1`、`POOL_FULL=0`；`CRASH_COUNT=2` 是脚本统计的
正常 `[FRAME]` 用户态帧，不是 GPF。对应截图 `00b-lock.png`、`00c-login-error.png`、
`00d-desktop-after-unlock.png` 及 `02`–`11` 系列。

# 边界与未闭环

- 仅 QEMU 合成环境，不代表真机已验证。
- 口令 `hepu123` / `hepu456` 是本回归夹具，不是发行版默认口令；仓库不内置默认口令。
- 只覆盖 32 位当前机主（uid 0）的锁屏/解锁与改密；32 位普通用户独立密码、用户选择、组模型仍属 `OPEN-08`。
- 32 位 kheap 主链已单独审计并在 M8 后续提交中移除 24MB bump 兜底；当前主链健康，证据见 `docs/status/kheap32-2026-11-30/`。OBS-08 野指针源仍未定位。
- 64 位认证/锁屏未在本批重测；本次只保证 64 位内核编译通过。
