# P2 32 位门禁稳定性取证（2026-12-12）

## 结论

`tools/gate.sh` 全量门禁通过：

```text
GATE: PASS
```

- 32 位构建 0 error，64 位构建 0 error
- VFS 跨启动写/读 PASS
- 32 位带盘冒烟 `p3-security: passed=2 failed=0 skipped=0`
- 32 位 kunit 连续 3 次 `ALL PASS`
- 64 位 `gate64.sh`：shell UP、shell SMP2、desktop SMP2 全 PASS
- 布局审计：`AUDIT: PASS`、`MATRIX: PASS`、`cells=612`

## 之前的失败点

32 位桌面切到用户态后，`hepu_exec("/bin/udesk.elf")` 不再返回
`init_sequence`，而 kunit 自动运行和 `kunit_init()` 原来都放在
`init_sequence` 返回之后。结果冒烟日志只到 `[UDESK] main loop alive`，
没有 `[KTEST] RESULT`，70 秒超时判 FAIL。

## 修复

提交 `5e2748f`：

- `kunit_bootstrap()` 从 `init_sequence` 返回后抽出，改为幂等初始化。
- `kunit_autorun()` 幂等；hpdesk 路径行为不变。
- 32 位 `desk_udesk` 在 `hepu_exec` 前查询启动参数
  `hepu.kunit=1`，命中时先跑 kunit，再进用户桌面。
- `tools/regress/smoke32.sh` 和 `tools/gate.sh` 的测试 QEMU
  显式传 `-append "hepu.kunit=1"`，并把 32 位超时从 70 秒放宽到 120 秒。
- 启动命令行在早期缓存，避免内核初始化覆盖 multiboot 命令行区后读不到。

## 证据

- `gate-full.log`：`tools/gate.sh` 完整输出，最后一行 `GATE: PASS`
- `smoke32-summary.txt`：32 位带盘冒烟判据
- `smoke32-serial.log`：32 位带盘启动串口，含 `[KTEST] RESULT: ALL PASS`
  和 `p3-security` 2/2/0
- `kunit_1-tail.txt`、`kunit_2-tail.txt`、`kunit_3-tail.txt`：三次连续启动结果
- `gate64.log`：64 位 shell UP/SMP2 与 desktop SMP2 日志

## 边界

本轮只证明全量门禁在当前 QEMU 环境连续通过一次，不替代 P1 三台真机。
64 位 desktop 标记缺失的历史 flake 本轮未复现；发布前仍建议再跑一次
全量门禁确认。
