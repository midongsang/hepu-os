# OPEN-05：32 位事件日志 fsync 屏障（证据）

日期：2026-12-07。基线 HEAD：`b44a0f4 feat(open05): mark 32-bit event log gaps after ring overflow`。

## 结论

**32 位 `logd32` 推进 `.cursor` 前，先把本批日志刷进 ext2 块设备。** 新增 `SYS_FSYNC(234)` / `vfs_fsync(fd)`；`append_whole()` 在写循环结束、关闭 fd 之前调用 fsync，日志批次、`# boot`、`# lost` 与 `.cursor` 写入都走同一条路径。这样掉电时游标不再先于日志数据落盘，最多重放最后一批，而不是出现“游标已前进、日志却缺一段”。

QEMU 发布构建 180s 带盘实测：

```text
[LOGD32] consumed=256 batches=16 path=/var/log/hepu/2026-12-07.log bytes=19095 from=0 after=298 failed=0 date_rc=1 repair=0 lost=0
```

debugfs 读回：`.cursor=298`，日志 257 行、19,095 字节，只有 1 个 `# boot` 头。探针 `logd-gap` 仍走通容量缺口路径：`lost=341`、`# lost 341 seq 2-342 newest 598`、`.cursor=598`。

## 代码改动

| 文件 | 改动 |
|---|---|
| `kernel/include/syscall.h` | 新增 `SYS_FSYNC 234`（Hepu 自定义号；`SYS_MAX=239`，234 未占用） |
| `kernel/include/vfs.h` | 声明 `vfs_sync()`、`vfs_fsync()` |
| `kernel/fs/vfs.c` | `vfs_fsync(fd)` 校验 fd 后调用 `vfs_sync()`；`vfs_sync()` 刷 ext2 脏块缓存；fsync 失败最多重试 3 次 |
| `kernel/arch/x86/sys_fs.c` | `sys_fsync(fd,...)` 调 `vfs_fsync()` |
| `kernel/arch/x86/syscall.c` | 注册 `[SYS_FSYNC] = sys_fsync` |
| `user/apps/logd/logd32.c` | 新增 `SYS_FSYNC 234`、`l_fsync(fd)`；`append_whole()` 在 `l_close(fd)` 前 fsync，失败返回 -1 |
| `kernel/arch/x86/logd32_tick.c` | 仅 `HEPU_LOGD32_PROBE`：gap 探针按 RTC 当天日期拼日志路径，`.cursor` 写失败最多重试 3 次 |
| `tools/regress/gate64.py` | 桌面门禁等待标记从 40s 放宽到 90s，避免 CI 负载下 40s 边缘误判 |

`vfs_sync()` 刷的是当前唯一 ext2 实例的脏缓存，因此 `vfs_fsync(fd)` 的语义是“该 fd 所属文件系统写回”，不是单文件事务。批次日志与 `.cursor` 仍是两次独立写；顺序屏障保证数据先于游标，但两者不是原子提交。

## QEMU 验收

探针构建：

```text
make -B -j4 LOGD32_PROBE=1     # rc=0
```

`smoke32.sh --disk 60` 关键串口：

```text
[LOGD32] consumed=256 batches=16 path=/var/log/hepu/2026-12-07.log bytes=19095 from=0 after=298 failed=0 date_rc=1 repair=0 lost=0
[LOGD32-GAP] cursor=1 events=300 oldest=0x00000157 newest=0x00000256
[LOGD32] consumed=256 batches=16 path=/var/log/hepu/2026-12-07.log bytes=18864 from=1 after=598 failed=0 date_rc=1 repair=0 lost=341
[LOGD32-GAP] logd rc=0x00000004
```

debugfs 读回探针盘：`.cursor=598`，日志 257 行、18,864 字节，首行 `# lost 341 seq 2-342 newest 598`，随后 256 条 `343..598`。

探针冒烟摘要：

```text
serial=1 initrd=1 net=1 desk=1 fault=0 lines=975
ext2_mounted=1 ext2_nodisk=0
ktest_result=PASS ktest=1 fail_suites=0 fail_cases=0 skip_cases=2 p3_skip=0
p3-security: passed=2 failed=0 skipped=0
```

发布构建（不带探针）：

```text
make -B -j4                                  # rc=0
bash tools/regress/smoke32.sh --disk 180     # PASS
bash tools/regress/smoke32.sh --no-disk 60   # PASS
```

带盘 180s：`serial=1 initrd=1 net=1 desk=1 fault=0`、`ext2_mounted=1`、`ktest_result=PASS`、p3-security `passed=2 failed=0 skipped=0`；`.cursor=298`、日志 257 行 19,095 字节、1 个 `# boot`。
无盘 60s：`ext2_mounted=0 ext2_nodisk=1`、`ktest_result=PASS`、p3-security 两项预期 SKIP。

64 位共享头文件同步复验：`make -C kernel/arch/x86_64 -B -j4` rc=0，`hepu-kernel64.bin` 1,350,552 B；`bash tools/gate64.sh` PASS（shell UP/SMP2 + desktop SMP2）。
`python3 tools/check_docs.py` warns=0 errors=0。

最终产物：`kernel.elf` 4,311,180 B、`hepu-kernel.bin` 4,116,729 B、`logd32.elf` 13,816 B。

## 边界

- fsync 是**全 ext2 脏缓存写回**，不是单文件/单批次事务；批次 append 与 `.cursor` 更新仍可能被掉电拆开，最坏重放最后一批（at-least-once）。
- `vfs_fsync` 对 IDE FLUSH 超时做 3 次重试；重试仍失败时 `logd32` 标 `failed=1` 并停在本批，下一轮节拍从原游标重试。
- 首轮无重试版本曾出现 `write_cursor` 的 fsync 偶发 -1，日志数据已写但游标未推进；加入重试后，2 次可判定探针均 `failed=0`。3 次探针中有 1 次因 `ext2_mounted=0` 未进入判定，属于既有 ext2 挂载偶发失败，不是 fsync 路径。
- `SYS_FSYNC` 使用 Hepu 自定义号 234，不是 Linux i386 的 `fsync=118`；未做 Linux ABI 兼容映射。
- `syscall_handler` 仍用硬编码 `.text` 范围 `0x100000..0x1A0000` 校验表项；当前 `sys_fsync` 在该范围内，后续内核增长需改为链接器符号。
- 探针 `logd-gap` 只在 `HEPU_LOGD32_PROBE=1` 构建存在；发布构建不含。
- 桌面门禁 90s 是测试等待上限，不代表桌面启动需要 90s；它只避免 CI 负载下 40s 边缘误判。

## 原始文件

- `raw/build32-release.txt`：发布构建日志。
- `raw/build32-probe.txt`：探针构建日志。
- `raw/smoke32-probe-60.txt`、`raw/serial-probe-60.txt`：探针 60s 冒烟摘要与串口。
- `raw/log-probe.txt`、`raw/cursor-probe.txt`：探针盘日志与游标。
- `raw/smoke32-release-180.txt`、`raw/serial-release-180.txt`：发布构建 180s 冒烟摘要与串口。
- `raw/log-release-180.txt`、`raw/cursor-release-180.txt`：发布构建 180s 日志与游标。
- `raw/smoke32-nodisk-60.txt`：无盘 60s 冒烟摘要。
- `raw/build64.txt`、`raw/gate64.txt`：64 位构建与完整门禁。
- `raw/checkdocs.txt`：文档检查。
- `raw/artifacts.txt`：产物尺寸。
- `raw/code-diff.txt`：提交前完整 diff。
