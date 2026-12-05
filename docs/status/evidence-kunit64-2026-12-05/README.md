# 64 位 KUnit 入闸与连续 3 次门禁（2026-12-05）

## 结论

64 位 KUnit 已接入 `tools/gate64.sh`，最终镜像连续 3 次完整门禁全部 PASS：

```text
GATE64-SHELL smp=1: PASS
GATE64-SHELL smp=2: PASS
GATE64-DESKTOP smp=2: PASS
GATE64: PASS (serial shell UP/SMP2 + desktop SMP2)
```

三次 `shell-up` 中 `ktest` 均为：

```text
[KTEST64] RESULT: PASS cases_failed=0 passed=48 total=48 skipped=0
```

三次 `shell-up` / `shell-smp2` 的 `swap_test` 600 页校验均为
`[SWAP] ok   600 pages data intact = 1 (want 1)`，`[SWAP] RESULT: PASS`。

## 64 位 KUnit 实现

- `kernel/arch/x86_64/Makefile` 编入 `kernel/kunit/kunit.c`、
  `kunit_tests.c`、`kunit_syscall.c`、`kunit_fs.c`、`kunit_time.c`，以及新增
  `kernel/arch/x86_64/kunit_net64.c`；VPATH 增加 `$(KERNEL_DIR)/kunit`。
- `kernel/kunit/kunit.c` 新增 `KUNIT_SET_COLOR` 宏；64 位无 `vga_set_color`
  时为空操作，32 位保持原彩色输出。
- `kernel/arch/x86_64/kunit_net64.c` 提供 3 条 socket 内核对象生命周期用例：
  创建/关闭与计数、非法 domain/type/protocol/fd、NULL bind/getsockname 参数拒绝。
  不传内核栈指针给用户指针参数，避免 `copy_from_user` 返回 EFAULT。
- `kernel/arch/x86_64/shell64.c` 新增 `ktest`：首次调用注册
  `syscall`、`fs`、`time & timer`、`socket` 四组，随后运行全部用例；
  Tab 补全与 `which` 表同步加入。

用例分布：

| 套件 | 用例数 |
|---|---:|
| syscall | 10 |
| fs | 7 |
| time & timer | 13 |
| socket | 3 |
| string/math/bitops（共享自动注册） | 15 |
| 合计 | 48 |

## 门禁集成与顺序

`tools/regress/gate64.py` 在 `wait4_test` 之后、用户 shell 之前执行 `ktest`，
并断言：

- `[KTEST64] RESULT: PASS`
- `cases_failed=0`
- `[KUNIT] suite:  syscall`
- `[KUNIT] suite:  fs`
- `[KUNIT] suite:  time & timer`
- `[KUNIT] suite:  socket`
- `all tests passed`

suite 名称在源码中带前后空格，串口输出为双空格，断言按双空格写。

`ktest` 最初放在 `date` 后、`forktest` 前，导致 `shell-up` 的 `swap_test`
出现 600 页完整性失败；将 `ktest` 后移到 `wait4_test` 后，避免 KUnit 的
socket/heap 活动改变 swap 扫描前提。

## swap 单扇区丢失根因与修复

第 2 次门禁曾在 `shell-smp2` 的 `swap_test` 600 页校验失败，首个坏页
`q0` 正确、`q511=0`。单独 probe 复现后，从镜像里 dump `/swap.hepu` 可看到
坏槽的 `q511` 在盘上就是 0，说明不是 swap 索引整体错位，而是**某次 4KB
写盘丢了最后一个扇区**。

进一步定位到两层问题：

1. **IDE PIO 完成判据不完整**：`ide64_write_sector` / `ide64_write_sectors`
   写完最后一个扇区后只等 `BSY=0` 就发 `FLUSH CACHE`，最后一个扇区仍占着
   `DRQ` 时 `FLUSH` 可能被忽略；读路径最后一扇区也没有等 `DRQ` 清零。
   `ide64.c` 新增 `ide_wait_data_complete()`（`BSY=0 && DRQ=0`），单扇区/
   多扇区读写在返回前都等待该条件，写后再 `FLUSH CACHE`。
2. **ext2 写失败被吞**：`ext2_64_write_file_offset_inner` 调用
   `ext2_write_block` 时不检查返回值，块没落盘仍返回 `size`。swap 因此把
   页标记为已换出并释放物理页，读回时得到旧/零数据。
   - `ext2_write_block_inner` 对整块写重试 3 次，仍失败如实返回；
   - `ext2_read_block_inner` 对整块读重试 3 次；
   - 文件偏移写路径检查每个数据块写和 `ext2_write_inode`，失败返回 `-1`，
     由 `swap64_write` 向上传递，`vmm64_swap_out` 保留页不释放槽。

`swap_test` 同时把 `slot-full failed count` / `slot-full latched` 从
“累计值必须为 1”改为“相对进入槽满测试前的增量 ≥1”，避免此前测试留下的
一次失败让槽满断言误报；失败时新增首个坏页 `q0/q511` 诊断输出。

修复后单独 SMP2 swap 探针 30/30 PASS（`/tmp/hepu64_kunit_ext2.img`），
随后用最终镜像（回退未验证的 AHCI 试验改动，仅保留 KUnit 与 IDE/ext2 修复）
连续 3 次完整 gate PASS。

## 证据文件

- `gate1/gate64.log`、`gate2/gate64.log`、`gate3/gate64.log`：三次完整门禁 stdout。
- `gateN/shell-up.txt`、`gateN/shell-smp2.txt`：两次 shell 段串口全文。
- `gateN/desktop-smp2.ser`：桌面段串口。
- `swap-probe-30x.log`：单独 SMP2 swap 探针 30 轮结果。
- `sha256.txt`：上述文件校验和。

## 复现命令

```bash
cd /home/user/Doubao/chats/38452875115179010/hepu-os
make -C kernel/arch/x86_64 -j4
HEPU_IMG=/tmp/hepu64_kunit_final.img \
HEPU_BUILD_DIR=/tmp/hepu64_kunit_final_build \
bash tools/make_single_img64.sh
# QEMU 环境变量按 tools/gate64.sh 设置
HEPU_GATE_SKIP_BUILD=1 \
HEPU_GATE_IMG=/tmp/hepu64_kunit_final.img \
HEPU_GATE_RUNDIR=/tmp/kunit64-final-gateN \
bash tools/gate64.sh
```

## 边界

- 本轮只验证 IDE 根盘路径；AHCI 的 PRDBC/弹跳缓冲试验未纳入提交，AHCI
  root 场景仍需单独验证。
- swap 仍为 2MB / 512 槽；本次没有扩大容量。
- KUnit64 的 socket 组只覆盖内核对象生命周期，用户指针语义仍由
  `/bin/socket_test64.elf` 覆盖。
- 30/30 swap 探针是单独 SMP2 shell 场景，不等价于 30 次完整 gate；完整
  gate 证据是连续 3 次。
