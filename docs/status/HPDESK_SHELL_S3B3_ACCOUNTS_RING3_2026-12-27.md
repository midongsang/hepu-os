---
title: "hpdesk 能力迁入 S3b（切片 3）：Settings Accounts 真实后端 + 登录账户切换 + SYS_AUTH ABI 3"
status: active
sys_version: 0.69.1
updated: 2026-12-27
owner: status
source_of_truth: docs/planning/DESKTOP_APPEARANCE_MIGRATION_2026-12-26.md
---
# hpdesk 迁入 S3b 切片 3：Accounts 后端与登录账户切换（2026-12-27）

> 范围：64 位 ring3 唯一桌面 `/bin/udesk64.elf`、内置 `/bin/settings_gui.elf` 与 64 位内核 `SYS_AUTH`。承接 S3b 切片 2（图形 OOBE / `HEPU_AUTH_ABI=2`）；`hpdesk.c` 仍为基线，32/64 内核不合并。本切片交付 **Settings Accounts 真实页面（当前用户/角色/登录账户列表/改密）与锁屏登录页账户切换**。CJK 字体子集与 English/中文界面切换、IME 模式/候选/词频与 Settings Input 页、锁屏揭示/解锁淡出动画仍未迁，S3b 不宣称整体完成。

## 1. 内核 ABI：`SYS_AUTH ABI=3`

`kernel/include/hepu_auth.h` 将 `HEPU_AUTH_ABI` 2 → **3**，保留既有 STATUS/VERIFY/CREATE，新增三条命令与结构体（口令仍只保存 SHA-256 hash，不新增明文存储）：

| 命令 | 调用者门禁 | 结构/参数 | 行为 |
|---|---|---|---|
| `HEPU_AUTH_CMD_LIST(3)` | 任意 ring3 只读 | `hepu_auth_list_t*` | 枚举 `/account.conf` 机主 + `/users.conf` 已激活本地账户（最多 9 项：1 机主 + 8 本地；跳过与机主重名及非法角色项），填 `name[32]/role/owner` 与 `abi=3` |
| `HEPU_AUTH_CMD_LOGIN(4)` | 仅 `/bin/udesk64.elf` | `hepu_auth_login_t*` | 校验 ABI/名/口令；机主走 `auth64_verify_password()` 并 `auth64_session_clear()`，附加账户走 `accounts64_authenticate()` 并 `auth64_session_set()`；成功返回 1，失败返回 0；串口 `[AUTH] desktop login user=... ok=... role=...` |
| `HEPU_AUTH_CMD_CHANGE_PW(5)` | `/bin/udesk64.elf` 或 `/bin/settings_gui.elf` | `hepu_auth_changepw_t*` | 按当前 session 用户改密：机主调用 `auth64_change_password()` 写 `/account.conf`（保留 role/adminhash）；附加账户调用 `accounts64_change_password()` 写 `/users.conf`；返回 0 成功 / -2 旧口令错误 / -3 新口令长度非法 / -4 落盘失败；串口 `[AUTH] desktop chpw user=... rc=...` |

- `auth64.c` 新增 `auth64_owner_role()`（返回 `/account.conf` 的 `g_role`，不受 session 覆盖）与 `auth64_change_password()`（校验旧口令、新口令 6..55 字节、落盘失败回滚、写入后串口 `[AUTH] password changed user=...`）。
- `accounts64.c` 新增 `accounts64_role_at()` 与 `accounts64_change_password()`（校验旧口令、6..55 字节、持久化失败回滚）。
- `syscall64_full.c` 的 `wrap_auth` 升级为 `s3b_current_is_exe()` 精确 exe 门禁；`LIST` 仅用 `copy_to_user` 返回，`LOGIN`/`CHANGE_PW` 均做用户地址与 ABI 校验。`VERIFY/CREATE` 保持兼容且仍只允许 `udesk64`。

## 2. 锁屏登录页账户切换

`desk_shell.c` 新增 `auth_refresh_accounts()`（调用 `SYS_AUTH LIST`，失败时回退 `STATUS` 仅显示当前用户）、`lock_acct_count/name/is_owner/select_current_account/cycle_account`：

- `lock_begin_login()` 刷新账户列表并默认选中当前用户（`/account.conf` 机主或当前 session 用户）。
- Tab / `0x0F`、左右方向键或点击用户名区域循环切换账户；头像首字母取所选用户名首字大写；多账户时在用户名下方绘制 `TAB / CLICK TO SWITCH ACCOUNT`，单账户不显示。
- 登录提交改走 `HEPU_AUTH_CMD_LOGIN`（不再只向机主 `VERIFY` 提交）：错误保持纸面红字 `Wrong password, please try again` 并清空输入；成功后打印 `[LOCK] auth ok user=... (owner|local), starting unlock` 并解锁回桌面。

## 3. Settings Accounts 真实页面与改密表单

`settings_gui.c` 移除 Accounts 的 `PENDING BACKEND` 占位项，接入真实后端：

- 页面信息：`CURRENT USER`、`ROLE`（`DEVELOPER` / `NORMAL`）、`SIGN-IN ACCOUNTS`（`N LOCAL ACCOUNTS`）与 `SIGN-IN:` 名单；每次进入/每 100 tick（非表单态）刷新 `STATUS` + `LIST`。
- `CHANGE PASSWORD` 按钮打开三字段表单：`CURRENT PASSWORD` / `NEW PASSWORD (6-55 CHARS)` / `CONFIRM NEW PASSWORD`，输入以 `*` 掩码；支持 Tab/Up/Down 切字段、Enter 下一字段/提交、Backspace 退格、Esc 取消、鼠标点选字段与 UPDATE/CANCEL。
- 客户端校验与提示：空旧口令 `ENTER CURRENT PASSWORD.`；新口令长度 6..55 `NEW PASSWORD MUST BE 6-55 CHARS.`（旧口令错误/更新成功时表单关闭并回 Accounts 页）；两次不一致 `NEW PASSWORDS DO NOT MATCH.`；内核返回旧口令错误显示 `CURRENT PASSWORD IS INCORRECT.`，成功显示绿色 `PASSWORD UPDATED.`；串口打印 `[SETTINGS-GUI] accounts password updated user=...` 或 `accounts password update FAIL reason=old-password|length|storage`。
- 布局与 800×540 设置中心一致（`CONT_X=184`，三字段框 `y=278+i*46`，UPDATE/CANCEL `y=414`，提示 `y=478`），无禁用占位。

## 4. QEMU 验证（1024×768，SMP2）

测试镜像：全新默认 `/tmp/s3b3/s3b3.img` 用于门禁；双账户夹具 `/tmp/s3b3/fixture.img` 注入 `/account.conf`（机主 `hepu` role=2 口令 `hepu1234`，`adminhash=sha256(adminpass)`）与 `/users.conf`（本地 `guest` uid=1001 gid=1000 role=1 口令 `guest1234`）。鼠标走 QMP `input-send-event` 绝对坐标，键盘走 HMP `sendkey`。

| 场景 | 结果 | 证据 |
|---|---|---|
| 配置账户冷启动 → 电源菜单 → 锁屏 → 登录页 | 默认选中机主 `hepu`，头像 `H`，提示多账户可切换 | `01-desktop-boot.png`、`02-lock-screen.png`、`03-login-owner.png` |
| 登录页切换账户 | Tab 后变为 `guest` 头像 `G`；错误口令 `bad` 红字拒绝；`guest1234` 登录成功，`[AUTH] session user=guest role=1`、`desktop login user=guest ok=1 role=1` | `04-login-guest-selected.png`、`05-login-guest-wrong-password.png`、`06-desktop-guest.png`、`serial-guest-switch-chpw.txt` |
| Settings Accounts 显示真实身份 | 以 guest 打开设置 → Accounts：`CURRENT USER guest` / `ROLE NORMAL` / `2 LOCAL ACCOUNTS` / `SIGN-IN: hepu, guest` | `07-launcher-settings-search.png`、`08-settings-accounts-guest.png` |
| 改密表单与校验负向 | 空提交显示 `ENTER CURRENT PASSWORD.`；错旧口令 `rc=-2` 显示 `CURRENT PASSWORD IS INCORRECT.`；新口令 `123` 显示 `NEW PASSWORD MUST BE 6-55 CHARS.`；两次不一致显示 `NEW PASSWORDS DO NOT MATCH.` | `09-chpw-form-empty.png`、`10-chpw-empty-validation.png`、`11-chpw-wrong-current-password.png`、`12-chpw-short-password.png`、`13-chpw-mismatch.png` |
| guest 改密成功与即时生效 | `guest1234` → `guest5678`：`[AUTH] desktop chpw user=guest rc=0`、`[SETTINGS-GUI] accounts password updated user=guest`，页面绿字 `PASSWORD UPDATED.`；锁屏后旧口令被拒、新口令解锁 | `14-chpw-typed.png`、`15-chpw-updated-guest.png`、`16-login-guest-after-change.png`、`17-login-old-password-rejected.png`、`18-unlocked-new-password.png`、`serial-guest-switch-chpw.txt` |
| `/users.conf` 持久化 | 提取 rootfs：`/users.conf` guest hash = `sha256(guest5678)=f318aa60...2e0cb09`；`/account.conf` 机主 hash/adminhash 未变 | `users-after-guest-chpw.conf.txt`、`account-after-guest-chpw.conf.txt`、`hash-check.txt` |
| 机主改密与管理员口令保留 | 以 hepu 打开 Accounts（`DEVELOPER` / `2 LOCAL ACCOUNTS`）；`hepu1234` → `hepu5678` 成功，串口 `[AUTH] password changed user=hepu`、`desktop chpw user=hepu rc=0`；锁屏旧口令被拒、新口令解锁（`owner role=2`） | `19-settings-accounts-owner.png`、`20-chpw-form-owner.png`、`21-chpw-owner-updated.png`、`22-login-owner-after-change.png`、`23-login-owner-old-rejected.png`、`24-unlocked-owner-new.png`、`serial-owner-chpw.txt` |
| `/account.conf` 持久化 | 提取 rootfs：`hash=sha256(hepu5678)=4389d7d9...afeb74df`，`role=2` 与 `adminhash=sha256(adminpass)=713bfda7...4f65baca` 原样保留；`/users.conf` 保持 guest5678 | `account-after-owner-chpw.conf.txt`、`users-after-owner-chpw.conf.txt`、`hash-check.txt` |
| 重启持久化 | 同一镜像关 QEMU 再启动：直接进桌面；锁屏后 `hepu5678` 解锁（`role=2`）；再次锁屏切 guest：`guest1234` 被拒，`guest5678` 解锁（`role=1`） | `25..30-reboot-*.png`、`serial-reboot-persist.txt` |
| `gate64.py --mode desktop --smp 2` | PASS | `gate64-desktop-smp2.txt` |
| `gate64.py --mode shell --smp 2` | PASS | `gate64-shell-smp2.txt` |
| 启动布局 | `check_boot_layout.py` OK：kernel=1,052,552/1,441,792 B（73.00%，margin=389,240） | 本轮构建输出 |

- 构建依赖修正：`user/Makefile` 为 `desk_shell.o`/`oobe_ui.o`/K2 GUI 应用补齐 `kernel/include/hepu_auth.h` 显式依赖，避免下次 ABI 升级残留旧 `.o`（本轮先手工重建后验证，补依赖后再构建产物与镜像内二进制 SHA-256 一致，见 `binary-sha256.txt`）。
- 证据目录：`docs/status/evidence-hpdesk-shell-s3b3-2026-12-27/`（30 张截图 + 3 份串口过滤 + 4 份配置提取 + 1 份 hash 对照 + 1 份二进制 hash + 2 份门禁日志）。
- 展示图：`docs/assets/desktop-s3b3-login-switch-2026-12-27.png`、`desktop-s3b3-accounts-2026-12-27.png`、`desktop-s3b3-chpw-2026-12-27.png`、`desktop-s3b3-login-reject-2026-12-27.png`。
- 全程无 `EXCEPTION` / `PANIC` / `STACK SMASH` / `GP fault` / `page fault`；两份门禁 PASS。

## 5. 边界与遗留

- 已完成：`SYS_AUTH ABI=3`（LIST/LOGIN/CHANGE_PW）；锁屏多账户切换与角色区分（机主/本地）；Settings Accounts 真实身份/角色/账户数展示；guest 与 owner 改密、错旧口令/长度/不一致校验、失败回滚路径中的落盘逻辑；`/users.conf` 与 `/account.conf` 持久化（保留 `role`/`adminhash`）；重启后新旧口令判定。
- 未完成（仍属 S3b，不宣称 S3b 完成）：
  1. CJK 字体子集与 English/中文界面切换（当前 TTF 仅 ASCII 32..126，Accounts/OOBE/锁屏文案仍英文）。
  2. IME 模式/候选/词频与 Settings `Input` 页后端。
  3. 锁屏揭示/解锁淡出动画。
- 已知边界：`HEPU_AUTH_MAX_ACCOUNTS=9`（1 机主 + 最多 8 个 `/users.conf` 本地账户），与既有 `ACCT_MAX_USERS` 上限对齐；`OPEN-DESK-TZ-01`、`OPEN-DESK-FILETIME-01`、`OPEN-DESK-TINY-REFLOW-01`、`OPEN-DESK-WHEEL-01`、`OPEN-DESK-S3A-BACKEND-01` 等既有 P2 仍保持开放，不受本切片影响。本切片新增 `[AUTH] password changed` 串口日志用于审计，未改变密码哈希算法与存储格式。