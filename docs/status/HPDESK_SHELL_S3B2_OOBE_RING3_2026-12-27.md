---
title: "hpdesk 能力迁入 S3b（切片 2）：ring3 图形 OOBE 首启向导 + SYS_AUTH ABI 2"
status: active
sys_version: 0.69.1
updated: 2026-12-27
owner: status
source_of_truth: docs/planning/DESKTOP_APPEARANCE_MIGRATION_2026-12-26.md
---
# hpdesk 迁入 S3b 切片 2：ring3 图形 OOBE 首启向导（2026-12-27）

> 范围：64 位 ring3 唯一桌面 `/bin/udesk64.elf` 的首启向导与 `SYS_AUTH` 创建后端；`hpdesk.c` 仍为基线，32/64 内核不合并。本切片只交付 **图形 OOBE**（语言 → 时区 → 账户类型 → 创建账户 → 完成页），Settings Accounts 改密、账户切换、CJK/语言切换、IME、解锁过渡动画仍在 S3b 后续切片，不计为完成。界面文案本切片为英文（TTF 子集仍是 ASCII 32..126），英文/中文可见切换留到 CJK 切片。
> **后续更新（2026-12-27）**：S3b 切片 3 已完成 Settings Accounts 真实后端（身份/角色/改密）与锁屏登录账户切换，并升级 `HEPU_AUTH_ABI=3`（LIST/LOGIN/CHANGE_PW），见 [S3b3 状态](HPDESK_SHELL_S3B3_ACCOUNTS_RING3_2026-12-27.md)。本文切片 2 的 ABI=2 描述保留为当时记录。

## 1. 启动触发与交互

- 启动顺序：`desk_shell` 获取 framebuffer 并 `auth_refresh_status()` 后判断是否进入 OOBE：
  - `auth status=configured`：沿用现有路径直接进桌面/锁屏，不启动 OOBE。
  - `auth status=none` 且 `/etc/hepushell/config.hsqml` 的 `skip_oobe: 0`（默认值，仓库默认配置已改为 0）：调用 `oobe_ui_start(fw, fh)`。
  - `auth status=none` 且 `skip_oobe: 1`：保留开发兜底，打印 `[OOBE] skipped by /etc/hepushell/config.hsqml (skip_oobe=1)` 后直接进桌面。
- OOBE 与桌面壳同进程渲染（全屏纸面 `#DADAD2` + `#F7F5F0` 圆角卡片、金色描边、`#33524E` 强调色、左下 `HEPU OS 0.69.3`），不使用桌面快照。
- 输入独占：`handle_input` 在锁屏/窗口管理之前拦截键盘与鼠标（含鼠标移动用于 hover 高亮），OOBE 激活期间桌面、顶栏、侧栏、通知均不接收事件；完成时恢复并刷新 `g_auth_status`。
- 鼠标与键盘均可操作：
  - 语言/时区/账户类型：点击选项直接选择并前进；数字键 `1..N` 直接选择并前进；左右/上下方向键改变选中项，Enter/Space 前进；Back 按钮或 Esc/Backspace 返回上一步。
  - 账户表单：鼠标点选字段或 Tab/Up/Down 切换焦点，Enter 下一字段，末字段 Enter 提交；Backspace 退格；密码框用 `*` 掩码显示、最多 55 字节；用户名最多 31 字节且不接受空格。
  - 完成页：Enter/Space 或点击 `Enter desktop` 进入桌面；首次进入桌面后才推送 `Desktop ready` 通知。

## 2. 四步内容与校验

1. **Welcome to HepuOS / Language**：`Chinese (Simplified)`（按键 1）与 `English (US)`（按键 2），默认选中 `English (US)`。选择写入 `/system.conf` 的 `lang=` 与 `/lang.conf`；中文界面标签留待 CJK 切片。
2. **Timezone**：6 个选项 `Beijing UTC+8`、`Tokyo UTC+9`、`Berlin UTC+1`、`London UTC+0`、`New York UTC-5`、`Los Angeles UTC-7`，对应 `utc_offset_min=480/540/60/0/-300/-420`。
3. **Account type**：`Normal user`（role=1，无管理员口令）与 `Developer`（role=2，必须填写管理员口令）。
4. **Create your account**：Developer 字段为 `ADMIN PASSWORD / USERNAME / PASSWORD (MIN 4) / CONFIRM PASSWORD`，Normal 字段为 `USERNAME / PASSWORD (MIN 4) / CONFIRM PASSWORD`。校验：用户名不能为空、密码至少 4 位、两次密码一致、Developer 必须填管理员口令且口令不超过 55 字节；错误红字显示在表单下方并聚焦到对应字段。
5. **Setup complete**：显示用户名首字母头像、`Welcome, <user>`、`Account (role) / Language / Timezone` 摘要与 `Enter desktop` 按钮。

## 3. 内核 ABI 与持久化

- `kernel/include/hepu_auth.h`：`HEPU_AUTH_ABI` 1 → **2**；`hepu_auth_create_t` 末尾新增 `uint32_t lang`（`HEPU_AUTH_LANG_ZH=1`、`HEPU_AUTH_LANG_EN=2`，与 `oobe64.c` 口径一致）与 `int32_t utc_offset_min`。
- `SYS_AUTH CMD_CREATE`（仅 `/bin/udesk64.elf`）：校验 ABI/角色/lang（必须 1 或 2）/时区（-720..840）；调用 `auth64_create_account()` 写 `/account.conf`（SHA-256 哈希，不新增明文存储）；写入：
  - `/system.conf`：`oobe_done=1\nlang=en|zh\nutc_offset_min=<offset>\n`
  - `/lang.conf`：`en\n` 或 `zh\n`
  - `rtc64_set_utc_offset_min(<offset>)`，串口日志 `[AUTH] desktop create user=... role=... lang=... tz=... rc=0`
- `rtc64_load_system_conf()`（新增，`kernel_main_64.c` 在 `auth64_init()` 后调用）：启动时从 `/system.conf` 解析 `utc_offset_min` 并恢复 `g_utc_offset_min`，串口打印 `[TZ] utc_offset_min=<n> source=/system.conf`。
- 状态文档与既有 `S3b 切片 1` 的 ABI 描述不同之处：旧 ABI=1 硬编码 `lang=en / tz=480`；本切片升级为 ABI=2，调用方与内核必须同版本构建。

## 4. QEMU 验证（1024×768，SMP2）

测试镜像由 `HEPU_IMG=/tmp/s3b2/s3b2.img HEPU_BUILD_DIR=/tmp/s3b2/build bash tools/make_single_img64.sh` 重建；默认配置 `skip_oobe: 0` 且无 `/account.conf`，使用 QMP `input-send-event` 绝对坐标与 HMP `sendkey` 操作。

| 场景 | 结果 | 证据 |
|---|---|---|
| 无账户首次启动 | `auth status=none` → `[OOBE] start: first boot wizard`；纸面 4 步进度条向导 | `kbd-01-language.png`、`mouse-01-language.png` |
| 键盘完成 Developer 账户 | `2`(English) → `1`(Beijing) → `2`(Developer) → `adminpass` / `hepu` / `hepu1234` / `hepu1234` → 创建成功 | `kbd-02..06-*.png`、`serial-kbd-dev.txt` |
| Developer 持久化 | `/account.conf` `user=hepu role=2 hash=sha256(hepu1234)` + `adminhash=sha256(adminpass)`；`/system.conf` `lang=en utc_offset_min=480`；`/lang.conf=en` | `account-kbd-dev.conf.txt`、`system-kbd-dev.conf.txt`、`lang-kbd-dev.conf.txt` |
| 鼠标完成 Normal 账户 | 点 `Chinese (Simplified)` → `Tokyo` → `Normal user`；点字段键入 `alice/pass1234/pass1234`；创建成功 | `mouse-02..09-*.png`、`serial-mouse-normal.txt` |
| 空用户名与密码不一致校验 | 红字 `Username cannot be empty` / `Passwords do not match`，修正后提交成功 | `mouse-04..08-*.png` |
| Normal/中文/东京持久化 | `/account.conf` `user=alice role=1 hash=sha256(pass1234)`；`/system.conf` `lang=zh utc_offset_min=540`；`/lang.conf=zh` | `account-mouse-normal.conf.txt`、`system-mouse-normal.conf.txt`、`lang-mouse-normal.conf.txt` |
| 完成后进入桌面 | `[OOBE] setup finished, entering desktop` → `(oobe)` 刷新 `auth status=configured`，桌面通知出现 | `kbd-07-desktop-after-oobe.png`、`mouse-10-desktop-after-oobe.png` |
| 重启已配置镜像 | 不再出现 `[OOBE] start`；直接桌面；锁屏 → 登录 → 用刚创建的 `hepu1234` `verify ok=1` 解锁 | `reboot-01..05-*.png`、`serial-reboot-configured.txt` |
| 时区恢复 | 重启中文/东京镜像串口 `[TZ] utc_offset_min=540 source=/system.conf`（同时配置账户跳过 OOBE） | `serial-tz-restore.txt`、`tz-01-tokyo-reboot.png` |
| `skip_oobe: 1` 开发兜底 | `auth status=none` 时打印 `[OOBE] skipped by ...`，无 `[OOBE] start`，直接桌面 | `skip-01-desktop.png`、`serial-skip-oobe.txt` |
| `gate64.py --mode desktop --smp 2` | PASS | `gate64-desktop-smp2.txt` |
| `gate64.py --mode shell --smp 2` | PASS | `gate64-shell-smp2.txt` |
| 启动布局 | `check_boot_layout.py` OK：kernel=1,050,184/1,441,792 B（72.84%，margin=391,608） | 本轮构建输出 |

- 证据目录：`docs/status/evidence-hpdesk-shell-s3b2-2026-12-27/`（7 张键盘流程 + 10 张鼠标流程 + 5 张重启锁屏 + 1 张东京重启 + 1 张 skip 桌面 + 5 份串口尾 + 6 份配置内容 + 2 份门禁日志）。
- 展示图：`docs/assets/desktop-s3b2-oobe-language-2026-12-27.png`、`desktop-s3b2-oobe-timezone-2026-12-27.png`、`desktop-s3b2-oobe-account-type-2026-12-27.png`、`desktop-s3b2-oobe-account-form-2026-12-27.png`、`desktop-s3b2-oobe-validation-2026-12-27.png`、`desktop-s3b2-oobe-welcome-2026-12-27.png`、`desktop-s3b2-oobe-desktop-2026-12-27.png`。
- 全程无 `EXCEPTION` / `PANIC` / `STACK SMASH`；两份门禁 PASS。

## 5. 边界与遗留

- 已完成：无账户首启 OOBE 触发与 `skip_oobe` 开关；纸面 4 步 + 完成页；鼠标/键盘操作与返回；账户类型/用户名/密码/确认/管理员口令校验；`SYS_AUTH ABI=2` 接收 lang/tz 并写 `/account.conf` `/system.conf` `/lang.conf`；启动恢复 `utc_offset_min`；已验证重启跳过 OOBE 并用新账户解锁。
- 未完成（仍属 S3b，不宣称完成）：
  1. Settings `Accounts` 页真实后端（当前用户/角色展示、改密 ABI 与 UI）。
  2. 账户切换（`auth64_session_set/clear` 的 ring3 ABI、多账户列表/锁屏切换 UI）。
  3. CJK 字体子集与 English/中文界面切换（OOBE 目前 UI 文案仍英文；选择中文只落盘 `/lang.conf=zh`）。
  4. IME 模式/候选/词频与 Settings `Input` 页后端。
  5. 锁屏揭示/解锁淡出动画。
- 已知开放项：`OPEN-DESK-TZ-01`（P2）仍开放——本切片让 OOBE 的 `utc_offset_min` 持久化并在启动恢复内核偏移，但 ring3 顶栏/Files 仍沿用旧的固定 +8/墙钟显示约定，**未**把顶栏/Files 切到统一本地时区函数；时区选择的“可见桌面时钟变化”属于该时间契约统一项，不宣称已解决。
