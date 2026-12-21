# P1-6 证据（2026-12-21）

对应整改项见 `docs/planning/EXTERNAL_REVIEW_REMEDIATION_2026-12-21.md`，执行结果见
`docs/status/P1_6_STUB_LABELING_2026-12-21.md`。

| 文件 | 命令/场景 | 结果 |
|---|---|---|
| `build32_tail.txt` | `make -j2` | 32 位内核构建成功，生成 `build_v250/hepu-kernel.bin` |
| `stub_serial.txt` | QEMU i386 正常启动 `build_v250/kernel.elf`（`-m 256 -smp 1 -display none -no-reboot`，25s 截断）后过滤 `[AI]/[ENT]/[DIST] STUB` | 3 次 AI 模型加载拒绝 + STUB init；1 次 ENT STUB init；4 次 DIST 节点加入拒绝 + STUB init |
| `clean_parallel_build_check.txt` | `git archive HEAD` 干净副本覆盖最终 `Makefile`（含 `$(OBJS): | dirs`、`.DEFAULT_GOAL := all`、`-std=gnu11`）后 `make -j8`（复现 CI 无 `build_v250/` 环境） | 构建成功，生成 `kernel.elf` 与 `hepu-kernel.bin`，0 Error |
| `ci_success.txt` / `ci_run_summary.json` | GitHub Actions run `50770062793`（head `fd3d2a1`） | `completed/success`；14 个有效步骤全部 success（含 64 位构建、32 位 KUnit、打包、QEMU 冒烟、P1-5 两个新步骤） |
| `kunit32.log` | `python3 tools/ci/kunit32.py build_v250/kernel.elf /tmp/kunit32_p16.log --timeout 90` | 56 套件 / 629 通过 / 0 失败 / 6 跳过，`[KTEST] RESULT: ALL PASS` |

说明：

- 三个桩模块的 STUB 日志现在同时写入 COM1，串口原始日志已保留；正常启动 25 秒后由
  `timeout` 结束（退出码 124），不影响启动日志取证。
- `stub_serial.txt` 中 `load model rejected` / `join rejected` 各多次出现，分别来自
  `ai_init()` 的 3 次默认模型加载和 `distributed_init()` 的 4 次默认节点加入，说明
  `ai_load_model()` / `dist_cluster_join()` 已不再假成功置 `loaded=1` / `NODE_STATUS_READY`。