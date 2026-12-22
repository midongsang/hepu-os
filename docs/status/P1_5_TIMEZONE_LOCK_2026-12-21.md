---
title: "P1-5 执行结果：锁屏时区与文案（2026-12-21）"
status: active
updated: 2026-12-21
owner: status
---
# P1-5 执行结果：锁屏时区与文案（2026-12-21）

对应整改项：`docs/planning/EXTERNAL_REVIEW_REMEDIATION_2026-12-21.md` 第 5 条（P1-5）。

## 改动

- 新增 `kernel/include/hepu_localtime.h`：纯数学 `hepu_lt_from_utc()`，把 UTC 年月日时分秒
  与星期按分钟偏移换算为本地字段，覆盖跨日、负偏移与闰年；32/64 位共用。
- 新增 `kernel/include/rtc64_api.h`，并在 `kernel/arch/x86_64/rtc64.c` 实现本地时间 API：
  - `rtc64_set_utc_offset_min()` / `rtc64_get_utc_offset_min()`，默认 `+480`（UTC+8），
    合法范围 `-720..+840`，越界回落 480；
  - `rtc64_local_get_time()` 与 `rtc64_local_get_hours/minutes/seconds/day/month/year/weekday()`；
  - 内部 `rtc64_get_*`、`rtc64_get_timestamp()`、事件日志墙钟、TLS、HTTP 仍全部使用 UTC，
    仅 UI 展示做换算。
- `kernel/arch/x86/gfx64_compat_ext.c`：32 位兼容层提供同口径本地时间 API，抽出
  `rtc64_weekday_from_ymd()` 给原始星期与本地换算共用。
- `system.conf` 新增 `utc_offset_min=480`（兼容旧键 `tz_min`，缺省 480）：
  - `kernel/shared/desktop/hpdesk.c` 启动读取并打印 `[TZ] utc_offset_min=480 source=...`；
  - `kernel/arch/x86_64/oobe64.c` 首启写 `utc_offset_min=`，并调用
    `rtc64_set_utc_offset_min()` 立即生效；
  - `tools/dev_skip_oobe.sh`、`tools/regress/build_all.sh` 夹具同步该键。
- 桌面/锁屏时间来源：
  - `hpdesk.c` 的日期标签、顶栏时钟、灵动岛、桌面大时钟、锁屏大时钟、通知时间戳均改读
    `rtc64_local_get_time()`；64 位 `vga_printf` 不支持宽度修饰，新增 `hs_dt_text()` 手写日期串。
- 锁屏文案与首启体验：
  - 新增 `L10N_STR_LOCK_HINT_NOPASS`（“点击进入桌面” / `Click to enter desktop`），
    原有 `L10N_STR_LOCK_HINT` 改为“点击登录” / `Click to sign in`，旧索引不变；
  - 新增 `hs_lock_needs_login()` 与 `hs_lock_begin_login(via)`：无账户（无密码）时，锁屏
    点击或按键直接解锁到桌面；已配置账户时进入登录页，不绕过认证；
  - 点击、32 位锁屏按键、64 位锁屏按键三处入口统一走该逻辑；
  - 锁屏首次渲染打印诊断行 `[TZ] lock clock utc=... local=... wd=N offset=480 hint=...`。
- 新增测试：
  - `tools/ci/test_localtime.c`：host gcc 自测 4 个用例（同日 +8、跨日 +8、负偏移跨前一天、
    闰日跨月）；
  - `tools/ci/p1_5_timezone_smoke.py`：QEMU 固定 UTC `2026-12-21T03:45:00`，注入
    `system.conf`（`utc_offset_min=480`）与可选 `account.conf` 做两场景冒烟（详见证据 README）。
- CI：`.github/workflows/ci.yml` 在既有 `qemu_smoke` 后新增 `test_localtime` 自测与
  `p1_5_timezone_smoke.py` 两步。

## 验证

- 64 位内核构建成功；`python3 tools/check_boot_layout.py --kernel build_x86_64/hepu-kernel64.bin`：
  `kernel=1376960/1441792 bytes (95.50%), margin=64832`。
- 32 位内核 `make -j2` 构建成功；KUnit **56 套件 / 629 通过 / 0 失败 / 6 跳过 / `[KTEST] RESULT: ALL PASS`**
  （`make_single_img64.sh` 产物内 32 位内核路径未变；日志见证据目录 `kunit32.log`）。
- host 自测：4 个用例全部 `ok`，输出 `LOCALTIME SELFTEST: PASS`。
- `p1_5_timezone_smoke.py` 两场景 PASS：
  - 无密码：`local == utc + 480`、日期 2026-12-21 11:45、`wd=2`（Monday）、
    `hint=enter-desktop`；QMP 单击后串口出现 `state: lock -> unlocking (no password, click)` 与
    `state: login -> desktop (unlock fade done)`；
  - 已配置账户：`hint=signin`；单击仅出现 `state: lock -> login (click)`，未出现 `unlock fade done`。
- 既有 `qemu_smoke.py` 64 位冒烟：`SMOKE PASS: marker seen: [DESKTOP64] Hepu Desktop started via desk_registry`。
- 视觉证据（QEMU 1024×768，固定 UTC 03:45 → 本地 11:45）：
  - 无密码锁屏 `11:45 / December 21, Monday / Click to enter desktop`；
  - 无密码单击后到达桌面，顶栏与桌面大时钟均 11:45；
  - 已配置账户锁屏 `11:45 / December 21, Monday / Click to sign in`；
  - 已配置账户单击后进入账号 `dev` 登录页，未直接解锁。
- 文案汉字点阵覆盖：`点、击、登、录、进、入、桌、面` 均在
  `kernel/include/font_cjk_big.h` 的 `hepu_cjk_big[]` 中（脚本核对 8/8 命中）。

## 限制

- 中文新文案**未做截图验证**：尝试写 `/ime.conf` 切换中文未生效（64 位注册表实际文件是
  `/etc/registry.dat`），未把未切换成功的中文测试截图留作证据；当前截图均为英文界面。
  字号与 32 位 `l10n64_get_lang` 读取仍按既有注册表路径，无回归改动。
- QEMU 需 `-rtc base=utc` 才能让 RTC 作为 UTC；既有 `tools/ci/qemu_smoke.py` 使用
  `-rtc base=localtime`，P1-5 冒烟脚本显式传 `-rtc base=2026-12-21T03:45:00` 独立验证。
- 冒烟脚本的 debugfs 注入在改分区后必须重新读 `part` 再写回镜像；已修正，避免配置丢失。
- `tools/check_docs.py` 现有版本规则仍为 `sys_version 0.69.1`（`kernel/include/version.h` 实际
  0.69.3），本轮不擅改版本基线。
- 后续修复 32 位 CI 基线后，在线 GitHub Actions run `50770062793`（head `fd3d2a1`）已实际
  通过 P1-5 的 `test_localtime` 自测与 `p1_5_timezone_smoke.py` 两步（见
  `docs/status/evidence-p1-6-2026-12-21/ci_success.txt`）。