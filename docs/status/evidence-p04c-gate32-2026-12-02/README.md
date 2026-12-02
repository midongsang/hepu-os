# P0 出口门禁：32 位运行时回归（SYS-05 运行时子项）

日期：2026-12-02
状态：**PASS**（`tools/gate.sh` 整体 `GATE: PASS`）
提交基线：`ca86210`（P0-4b wait4 收口）
32 位构建：`build_v250/kernel.elf`
测试盘：`/tmp/gate32disk.img`

## 结论

本证据覆盖 `SYS-05` 的**运行时**子项：32 位构建、启动、VFS 跨启动、
p3-security 带盘执行、KUnit 连续 3 次启动。全部 PASS：

```
[1/6] 构建 32 位        ✓ 0 error
[2/6] 构建 64 位        ✓ 0 error
[3/6] VFS 跨启动        ✓ 写阶段 + 读阶段 PASS
[4/6] 带盘冒烟          ✓ p3-security 2 passed, 0 failed, 0 skipped
[5/6] KUnit 连续 3 次    ✓ 每次 ALL PASS（p3_skip=0）
[6/6] 结论              GATE: PASS
```

原始输出：[`gate32.txt`](gate32.txt)
KUnit 三次串口：[`kunit_1.txt`](kunit_1.txt)、[`kunit_2.txt`](kunit_2.txt)、[`kunit_3.txt`](kunit_3.txt)
VFS 跨启动：[`verify.txt`](verify.txt)
带盘冒烟：[`smoke32.txt`](smoke32.txt)

## 边界

- 本门禁没有覆盖 32 位桌面视觉与 32 位 RTC/时间 UI 的逐项截图；
  `SYS-05` 中“视觉/时间未复测”的表述仍然成立，不能拿本证据宣称
  32 位视觉/时间已验收。
- KUnit 每次只有 2 个用例通过（`passed=0x2`），数量仍然很少；这是
  现有 KUnit 集的事实，不冒充扩大覆盖。
- 32 位门禁与 64 位门禁分别 PASS；本轮没有跑同一进程内 32/64 双启动
  的联系表，不能替代双架构人工视觉对照。

## 32 位桌面 / 时间补充取证

同一 `ca86210` 基线的 `build_v250/kernel.elf` 用
`tools/regress/desktop32_direct.sh` 直启取证（绕过 UEFI 菜单，避免菜单画面
污染桌面帧）：

- `DESKTOP=1`、`BOOT_COUNT=1`、`CRASHED=0`
- 1920×1080，连续 8 帧 `NONBLACK = 2073600 / 2073600`（全屏非黑）
- 截图 [`desktop32-1920x1080.png`](desktop32-1920x1080.png)：32 位桌面、
  Settings/Appearance 面板、顶栏时钟 `02:04`、日期 `December 2, Wednesday`
- 原始串口 [`serial-desktop32.txt`](serial-desktop32.txt) 含
  `[EDESKTOP] desk_start on 32-bit`、`[LOCK] boot lock disabled`
- 状态 [`state-desktop32.txt`](state-desktop32.txt)

说明：截图里的 `02:04` 是 UTC，与取证时宿主机 UTC 一致；日期/星期正确。
本次补的是桌面视觉与时间显示，锁屏画面没有单独截图。
