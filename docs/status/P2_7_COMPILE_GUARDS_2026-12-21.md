---
title: "P2-7 执行结果：编译护栏与桌面应用映射统一（2026-12-21）"
status: active
updated: 2026-12-21
owner: status
---
# P2-7 执行结果：编译护栏与桌面应用映射统一（2026-12-21）

对应整改项：`docs/planning/EXTERNAL_REVIEW_REMEDIATION_2026-12-21.md` 第 7 条（P2-7）。
本轮仅处理 64 位内核编译护栏；32 位根 `Makefile` 的历史 `-Wno-implicit-function-declaration`
未改动（原计划明确“先修 64 位”）。

## 改动

### 1. 64 位隐式函数声明改为硬错误

- `kernel/arch/x86_64/Makefile` 删除遗留的 `-Wno-implicit-function-declaration`，
  增加 `-Werror=implicit-function-declaration` 与 `-Werror=override-init`。
- 逐项补齐 22 个文件的头文件/前置原型（50 条隐式声明告警归零），涉及 AHCI、ext2、
  gfx、进程/用户态、网络栈、TLS、桌面共享层等。
- 顺带修复一个真实链接期隐患：`kernel/net/tls_handshake.c` 原先调用不存在的
  `hmac(...)`，导致 64 位内核链接结果遗留未定义符号 `hmac`。改为调用真实
  `hmac_compute(..., &mac_len)`，校验返回值和 `mac_len == 32`，并要求收到的
  `server_finished_len == 32` 才置 `finished_verified=1`。
- 64 位 ELF 链接后 `nm ... | grep ' U '` 为空。

### 2. syscall 号唯一性编译期断言

- 新增 `kernel/arch/x86_64/syscall_num_check.h`：
  `_Static_assert(SYS_MAX > 0 && SYS_MAX <= 1024)`；
  以指定初始化数组 `[SYS_*] = 1`（173 项 native）与 `[SYSCALL_*] = 1`（125 项别名）
  检查撞号；在 `syscall64_full.c` 的 `SYSCALL_PIPE2` 定义之后包含。
  同一编号被重复初始化时，`-Werror=override-init` 直接使编译失败。
- 新增 `tools/check_syscall_unique.py`，编译前核对真实宏定义无撞号、且检查头清单无漏项/多项；
  `kernel/arch/x86_64/Makefile` 通过 `syscall_num_check.stamp` 在 `syscall64_full.o`
  前执行（改 `syscall.h` / `syscall64_full.c` / 检查头时自动重跑）。
- 护栏生效过程中暴露并清理了 `kernel/arch/x86_64/compat_gate.c` 的 `linux_map[]`
  两处重复初始化：`[55]` 与 `[53]`（值相同，属于重复表项，已删除冗余行）。

### 3. KUnit 套件表溢出硬失败

- `kernel/kunit/kunit.c` 增加 `suite_overflow_count`：`kunit_init()` 清零；
  `kunit_register_suite()` 表满（`KUNIT_MAX_SUITES=64`）时不再静默 return，
  递增计数并通过 VGA + COM1 串口打印 `[KUNIT] FATAL: suite table full (...)`；
  `kunit_run_all()` 检测到溢出计数 > 0 时串口输出
  `[KTEST] FATAL: suite table overflowed, refusing PASS` 并返回 `-1`。

### 4. 应用映射收成一张 X-macro

- `kernel/shared/desktop/hpdesk.h` 新增 `HEPU_APP_LIST(X)`，字段统一为：
  `id, command, title, glyph, icon_bmp, default_w, default_h, min_w, min_h,
  fullscreen_bits, maximizable, launcher_rank, dock_rank`。
  枚举由同一清单展开：`HS_APP_NONE=0`，旧 ABI 1..15 保持不变，
  末尾新增 `HS_APP_STORE=16`；`HS_APP_COUNT` 自动生成。
- `kernel/shared/desktop/hpdesk.c` 用 `g_app_meta[]` 统一驱动：
  默认启动器登记（launcher_rank 1..13 顺序与旧实现一致）、Dock 槽位（dock_rank 1..8，
  删除硬编码 `app_map[]` / `icons[]` / `icon_count=8`）、侧栏图标、标题、
  显示名本地化映射、窗口布局策略（`g_app_layout_specs[]` 由 X-macro 展开，补齐
  Browser/Calculator/Notes/About/Store/Game 的 spec）、`hs_app_internal_id()` 与
  `hpdesk_handle_pending_app()` 标题 switch 删除。
- `tools/audit_ui_layout.py` 改为解析 `HEPU_APP_LIST(X)` 生成 app id 与布局 spec
  （保留旧字面量 fallback）；实跑 `AUDIT: PASS (0 error, 0 warning)`。
- 明确的行为变化：`store` 不再走旧的 `store/about -> HS_APP_ABOUT` 兼容分支，
  现在打开独立的 App Store 占位窗口（标题 `App Store`，使用独立 layout spec，
  内容仍是 `hs_app_placeholder_render` 的占位文案）；真正的应用商店实现不在 P2-7 范围。

## 验证

| 项目 | 命令/方法 | 结果 |
|---|---|---|
| 64 位全量构建 | `make -C kernel/arch/x86_64 -B -j4` | RC=0，0 个 `implicit declaration of function`，0 error；见 `build64.log` |
| 64 位链接符号 | `nm build_x86_64/hepu-kernel64.elf \| grep ' U '` | 空（无未定义符号） |
| 启动布局护栏 | `python3 tools/check_boot_layout.py --kernel build_x86_64/hepu-kernel64.bin` | OK：1,377,216 / 1,441,792 字节（95.52%），余量 64,576 字节 |
| syscall 清单同步 | `python3 tools/check_syscall_unique.py` | OK：native=173 aliases=125 unique |
| 撞号负向验证 | 临时复制检查头把 `[SYS_FORK]` 改为重复项，按 64 位 `CFLAGS` 编译 `syscall64_full.c` 副本 | RC=1，`initialized field overwritten [-Werror=override-init]`（证明确实编译失败） |
| 隐式声明负向验证 | 临时测试文件调用无原型函数并加同一 flag | RC=1，`implicit declaration of function` |
| 32 位内核构建 | `make -j2` | 成功生成 `build_v250/hepu-kernel.bin` |
| 32 位 KUnit 回归 | `python3 tools/ci/kunit32.py build_v250/kernel.elf /tmp/kunit32_p27.log --timeout 90` | `KUNIT32: PASS`，`[KTEST] RESULT: ALL PASS`（56 套件 / 629 通过 / 0 失败 / 6 跳过） |
| KUnit 溢出硬失败 | 宿主桩编译 `kernel/kunit/kunit.c`，注册超过 64 套件后调用 `kunit_run_all()` | 返回 `-1`（`KUNIT_OVERFLOW_RET=-1`） |
| UI 布局审计 | `python3 tools/audit_ui_layout.py` | `AUDIT: PASS (0 error, 0 warning)`，策略表 16 条 |
| 64 位镜像打包 | `HEPU_IMG=/tmp/p27_single.img HEPU_BUILD_DIR=/tmp/p27_build bash tools/make_single_img64.sh` | RC=0，生成 256M 镜像 |
| 64 位 QEMU 冒烟 | `python3 tools/ci/qemu_smoke.py /tmp/p27_single.img /tmp/p27_smoke64.log --timeout 90` | `SMOKE PASS`，见到 `[DESKTOP64] Hepu Desktop started via desk_registry` |
| 64 位锁屏/桌面交互冒烟 | `python3 tools/ci/p1_5_timezone_smoke.py /tmp/p27_single.img` | `P1-5 TIMEZONE SMOKE: PASS`（无密码/有账户两场景） |
| 在线 GitHub Actions | run `50778350217`（head `08f31d5`） | `completed/success`；16 个步骤全部 success（含 64 位构建、布局/体积检查、32 位构建与 KUnit、打包、QEMU 冒烟、P1-5 两个步骤）；见 `ci_success.txt` / `ci_run_summary.json` |

证据目录：`docs/status/evidence-p2-7-2026-12-21/`。

## 限制与未覆盖

- 本轮未运行 64 位 KUnit 全量套件（现有 64 位 `shell_cmd_ktest` 仅注册 4 套件，属整改项
  P0-3 后续范围）；64 位侧验证为构建 + 无未定义符号 + 布局检查 + 两次 QEMU 冒烟。
- KUnit 套件表溢出的硬失败是用宿主桩注入 65 个套件验证的，未在 32/64 位 QEMU 内实际注册
  65 个套件触发。
- `About` 统一图标改为 `hs_ico_person`（旧 Dock 图标为 `hs_ico_grid_all`、旧侧栏映射为
  `hs_ico_sliders`，两者原本不一致）；本轮只跑 QEMU 启动/锁屏冒烟，未做 Dock/侧栏图标的
  逐像素截图对比，视觉差异需在后续桌面验收中确认。
- 32 位根 `Makefile` 仍保留 `-Wno-implicit-function-declaration`，且既有
  `unused-function/unused-variable` 告警未在本项清理。
- 推送后的在线 GitHub Actions run `50778350217`（head `08f31d5`）已完成且 conclusion=`success`，
  16/16 步骤成功、无跳过；未以本地日志代替 CI 结果。