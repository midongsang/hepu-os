# P1-5 证据（2026-12-21）

对应整改项见 `docs/planning/EXTERNAL_REVIEW_REMEDIATION_2026-12-21.md`，执行结果见
`docs/status/P1_5_TIMEZONE_LOCK_2026-12-21.md`。

| 文件 | 命令/场景 | 结果 |
|---|---|---|
| `boot_layout_check.txt` | `python3 tools/check_boot_layout.py --kernel build_x86_64/hepu-kernel64.bin` | 布局常量一致；64 位内核 1,376,960 / 1,441,792 B（95.50%），余量 64,832 B |
| `localtime_selftest.txt` | `gcc -Wall -Wextra -I kernel/include tools/ci/test_localtime.c -o /tmp/test_localtime && /tmp/test_localtime` | 4 个用例全部 ok，`LOCALTIME SELFTEST: PASS` |
| `kunit32.log` | `python3 tools/ci/kunit32.py build_v250/kernel.elf /tmp/kunit32_p15.log --timeout 90` | 56 套件 / 629 通过 / 0 失败 / 6 跳过，`[KTEST] RESULT: ALL PASS` |
| `p1_5_timezone_smoke.log` | `python3 tools/ci/p1_5_timezone_smoke.py /tmp/hepu_p15_tz.img --datadir <datadir>`（QEMU 固定 UTC 2026-12-21 03:45） | 无密码与已配置账户两场景均 PASS；`P1-5 TIMEZONE SMOKE: PASS` |
| `serial_no_password.log` | 无账户首启场景串口 | `[TZ] utc_offset_min=480 source=system.conf`；锁屏 `local=2026-12-21 11:45:01 wd=2 hint=enter-desktop`；单击后 `lock -> unlocking (no password, click)`、`login -> desktop (unlock fade done)` |
| `serial_configured.log` | 已配置 `dev` 账户场景串口 | `[TZ] utc_offset_min=480 source=system.conf`；锁屏 `local=2026-12-21 11:45:01 wd=2 hint=signin`；单击仅 `lock -> login (click)`，未直接解锁 |
| `lock_no_password.png` | QEMU 1024×768 无账户首启锁屏 | 显示 `11:45`、`December 21, Monday`、`Click to enter desktop` |
| `desktop_after_single_click.png` | 无密码锁屏单击后 | 到达桌面，顶栏与桌面大时钟均 11:45 |
| `lock_configured.png` | 已配置账户锁屏 | 显示 `11:45`、`December 21, Monday`、`Click to sign in` |
| `login_after_click.png` | 已配置账户锁屏单击后 | 进入账号 `dev` 登录页（输入框、Unlock、ESC to lock、VKB/PWR） |

说明：

- 截图固定 UTC 为 `2026-12-21T03:45:00`，本地偏移 +480 分钟，因此界面显示 11:45。
- 中文新文案（点击进入桌面 / 点击登录）未截图验证：写 `/ime.conf` 切中文未生效（64 位注册表
  实际文件为 `/etc/registry.dat`）；已用脚本确认 8 个汉字均在 `kernel/include/font_cjk_big.h`
  的 16×16 点阵库中。证据截图均为英文界面。
- 无密码场景截图与串口取自同一源码构建的 `/tmp/hepu_p15_tz.img`；已配置账户场景在重拍时
  显式注入 `system.conf` 后取串口与截图，`source=system.conf` 已核对。
- `tools/ci/qemu_smoke.py` 既有 64 位冒烟另行复跑通过：
  `SMOKE PASS: marker seen: [DESKTOP64] Hepu Desktop started via desk_registry`（未单独存日志）。