# SMP2 swap 回归失败证据（2026-12-09）

## 结论

`v0.65.0` 不满足“稳定可用”的发布条件：Legacy 3/3 能过，但连续 10 轮 `gate64` 在第 4 轮复现 `swap_test` 的 600 页数据完整性失败，属于**用户数据可能被静默破坏**的级别。

因此已撤下 GitHub Release `v0.65.0`（tag `v0.65.0` 保留），不再对外提供该镜像下载。

## 现场

失败轮次：`/tmp/hepu_final_gate10/run-4`（归档为 `raw/gate64-run-4.log`）。

```
GATE64-SHELL smp=1: PASS
GATE64: FAIL: swap_test failed
[SWAP] first bad page 451 q0=6005340439975035332 q511=0
[SWAP] FAIL 600 pages data intact = 0 (want 1)
```

`q0 = 0x53574150000001c4`，是第 452 页的页首标记；`q511 = 0`。不是单纯缺页，而是读回了**错页/残缺页**。

同一天另一次 10 轮启动的 run-1 也失败，首个坏页为 471：

```
[SWAP] first bad page 471 q0=6005340439975035352 q511=0
```

说明失败页不固定，不是单页常量错误。

## 已排除

- 原 `v0.65.0` 发布资产：3/3 Legacy + 3/3 UEFI 门禁通过，但 3/3 不足以覆盖该低频失败。
- 换出/换入全局串行锁：加上后仍复现。
- 先 TLB shootdown 再释放物理页：加上后仍复现。
- 测试侧首字符重复（`hhello` / `ddate` / `eexit`）与 VFS `fd=3` 假设：已分别修正测试夹具/断言，但第 4 轮失败发生在 `swap_test` 本体。

## 下一步

`SWAP-01` 作为 M66 的阻断项，先做可重复的单页/单槽定位：

1. 在 `swap64_write/read` 记录 `slot、file_off、首尾 qword、ext2 block`，确认是否同一 block 被两个槽复用。
2. 对 `ext2_64_write_file_offset` 在 1MB 以上偏移做独立写读回环，排除 ext2 大偏移/间接块映射。
3. 固定 `-smp 2` 下用单进程、单页循环复现，直到 10/10 通过；不靠重试。
4. 修完后再跑 Legacy 10 轮、UEFI 3 轮、物理真机，才允许 `v0.65.1` 发布。

## 证据文件

- `raw/gate64-run-4.log`：失败轮完整门禁日志。
- `raw/gate64-run-4-serial-excerpt.txt`：`swap_test` 坏页现场。
- `raw/gate64-run-1.log` ~ `raw/gate64-run-3.log`：前三轮 PASS。
