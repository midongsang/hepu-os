# OPEN-08：64 位 `fsck --fix` 安全子集（2026-12-05）

## 结论

64 位 `fsck --fix` 不再空转。修复范围限定为**超级块空闲计数漂移**：按块位图与
inode 位图重算 `s_free_blocks_count` / `s_free_inodes_count`，一致时不写盘，不一致
时写回超级块并同步。不移动、不删除任何数据块或 inode；inode/目录损坏仍只报
`ISSUES`，并输出“需手工修复”，不伪造修复成功。

## 验证

P1-5 驱动在 check 阶段后把 P1 根 ext2 的 `s_free_blocks_count` 故意改大 13
（`50936 -> 50949`），启动客户机执行：

```text
fsck --fix
[FSCK64] free blocks count 0xC704 -> 0xC6F7
 [FSCK-FIX] corrected superblock free counts (synced)
 [FSCK] RESULT: CLEAN
```

第二次 `fsck --fix` 幂等，输出 `[FSCK-FIX] free counts already consistent`。

修复后 `/cfg/p15/keep.txt`=`CFG_KEEP_2026`、`/data/p15/free.txt`=`DATA_FREE_2026`
仍可读；host `e2fsck -fn` 对 P1 切片：

```text
HEPU_ROOT: 102/57344 files (0.0% non-contiguous), 6409/57344 blocks
```

完整输出在 `raw/fsck-fix.txt`、`raw/serial-fsck-fix.txt`、
`raw/e2fsck-fsckfix-p1.txt`。

## 全量回归

同一 HEAD 跑 `bash tools/gate64.sh`：

```text
GATE64-SHELL smp=1: PASS
GATE64-SHELL smp=2: PASS
GATE64-DESKTOP smp=2: PASS
GATE64: PASS (serial shell UP/SMP2 + desktop SMP2)
```

KUnit 48/48（UP 与 SMP2 各一次），见 `gate-ktest.txt`；完整门禁日志 `gate64.txt`。

## 边界

- 只修 free 计数；坏 inode、坏块指针、目录结构损坏不会自动修复。
- 计数重算依赖块位图/inode 位图本身可读且可信；位图损坏时返回失败并跳过修复。
- 修复作用于当前挂载的 ext2（P1 根分区），P2/P3/P4 需先挂载/切换槽位；
  当前 shell `fsck` 没有设备参数，未做多槽位 fsck 分派。
- 未做 SMP2 并发读写下的 fsck 修复压力测试。
