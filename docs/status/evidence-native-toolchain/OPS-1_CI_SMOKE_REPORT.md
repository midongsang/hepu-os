# OPS-1：GitHub Actions 真实 QEMU 启动冒烟报告

日期：2026-12-17　状态：✅ 通过（GitHub Actions run `49865098477`）

## 交付
- `.github/workflows/ci.yml`：`Smoke-test with QEMU (headless boot)` 使用 `tools/ci/qemu_smoke.py /tmp/hepu64_single.img /tmp/serial.log --timeout 180`，不再 `echo SKIP`。
- `tools/ci/qemu_smoke.py`：headless QEMU（`-display none -vga std -serial unix:... -nic none`）启动，等待桌面启动标记 `[DESKTOP64] Hepu Desktop started via desk_registry`；检测 `PANIC-`、内核 halt、stage2 重启循环；完整串口日志写盘，成功后 `--settle` 再结束。
- CI artifact 包含 `/tmp/serial.log`、`/tmp/serial.log.qemu.txt`、单镜像及内核 ELF/BIN。

## CI 首次接入暴露并修复的问题
1. **BMI2 `shlx` 导致 PMM 初始化后重启循环**（run `49862441629`）：GitHub runner 新 GCC 默认目标生成 BMI2 指令，QEMU `qemu64` CPU 不支持 → `#UD` 后 stage2 重启。修复：`kernel/arch/x86_64/Makefile` 与 `user/Makefile` 显式加 `-march=x86-64 -mtune=generic`；`qemu_smoke.py` 增加 stage2 循环快速失败。
2. **Lua64 同样生成 `shlx`**（run `49864202863`）：`[LUA64] selftest start` 后 `vector=0x6 rip=0x1C99F9`，CI 内核反汇编确认 `luaH_resize` 中 `shlx`。修复：`LUA_CFLAGS` 同样加 `-march=x86-64 -mtune=generic`（commit `c80db61`）。

## 验收证据
- 本地（bundled QEMU）：`SMOKE PASS: marker seen: [DESKTOP64] Hepu Desktop started via desk_registry`。
- GitHub Actions `49865098477`（commit `c80db61`）：全部 Job 变绿，Smoke 步通过；下载 artifact 的 `serial.log` 含标记，664 行，无 PANIC。
