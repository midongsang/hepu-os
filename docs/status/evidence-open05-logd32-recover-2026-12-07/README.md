# OPEN-05：32 位事件日志尾部游标恢复（2026-12-07）

## 结论

`.cursor` 落后于当日日志最后一条事件时，`logd32` 现在会先扫描日志尾部，把游标恢复到最后一个事件 seq，再开始拉取。这样掉电后即使游标文件晚写或丢失，也不会把日志里已经存在的整批事件重新追加。

- 正常 boot 日志：伪造 `cursor=1`、日志尾 298，恢复为 `from=298 consumed=0 recover=298`，没有重放。
- 容量缺口日志：伪造 `cursor=1`、日志尾 598，恢复为 `from=598 consumed=1 bytes=72 recover=598 after=599`，只追加新事件 599。
- 发布构建 180s 带盘：`after=298 recover=0`，`.cursor=298`，日志 257 行 19,095 字节、1 个 `# boot`，无重复。
- 探针盘读回：日志 258 行 18,936 字节，`.cursor=599`，尾行是 `00000599 ... recov ... recover probe`，seq 599 只出现 1 次。

## 机制

`user/apps/logd/logd32.c` 新增：

- `scan_log_line()`：识别 `# boot ` 行并重置最大 seq；识别行首 8 位数字且后接空格的事件行，更新最大 seq。
- `recover_cursor_from_log(path, after)`：`after==0` 直接返回，避免新 boot 首批消费误用上一 boot 的日志；否则用 256 字节块流式读整个文件，按行扫描，返回 `max > after ? max : 0`。
- `main()` 在读完 `.cursor` 后调用恢复函数，`recovered > after` 时把 `after` 抬到恢复值；输出新增 `recover=<seq>`。

边界：

- 只处理 `after != 0`；游标为 0 时仍走新 boot 首批路径。
- 多个 `# boot` 时只取最后一个 boot 段，避免把旧 boot 的 seq 当成本次游标。
- 无 `# boot` 的 gap 日志从文件头统计。
- 若 `.cursor` 跨 boot 残留且删除失败，仍可能把旧 boot 尾部误当当前游标；启动清游标逻辑仍是第一道防线。
- 恢复只解决“游标落后日志”的重复窗口；append 与 cursor 仍是两次独立写，不是单事务。

## 探针结果

构建：`make -B -j4 LOGD32_PROBE=1`，rc=0；带盘 `bash tools/regress/smoke32.sh --disk 60`，最终干净运行 rc=0、`ext2_mounted=1`、`ktest_result=PASS`。

串口四段：

```text
[LOGD32] consumed=256 batches=16 path=/var/log/hepu/2026-12-07.log bytes=19095 from=0 after=298 failed=0 date_rc=1 repair=0 recover=0 lost=0
[LOGD32-RECOVER] cursor=1 newest=0x0000012A
[LOGD32] consumed=0 batches=0 path=/var/log/hepu/2026-12-07.log bytes=0 from=298 after=298 failed=0 date_rc=1 repair=0 recover=298 lost=0
[LOGD32-RECOVER] logd rc=0x00000004
[LOGD32-GAP] cursor=1 events=300 oldest=0x00000157 newest=0x00000256
[LOGD32] consumed=256 batches=16 path=/var/log/hepu/2026-12-07.log bytes=18864 from=1 after=598 failed=0 date_rc=1 repair=0 recover=0 lost=341
[LOGD32-GAP] logd rc=0x00000005
[LOGD32-RECOVER] cursor=1 newest=0x00000257
[LOGD32] consumed=1 batches=1 path=/var/log/hepu/2026-12-07.log bytes=72 from=598 after=599 failed=0 date_rc=1 repair=0 recover=598 lost=0
[LOGD32-RECOVER] logd rc=0x00000006
```

探针盘读回：

```text
.cursor=599
log size=18936 bytes, lines=258
# boot count=0
seq 599 count=1
tail:
00000597 ... INFO gap ... gap flood 298
00000598 ... INFO gap ... gap flood 299
00000599 ... INFO recov ... recover probe
```

探针 60s 共跑 3 次：前两次启动时 `[EXT2] selftest: mount FAIL`、摘要 `ext2_mounted=0`，属既有 ext2 挂载抖动，未跑到 logd 断言；第 3 次 `ext2_mounted=1` 并 rc=0。只有第 3 次计入验收，前两次摘要保留在 `raw/smoke32-probe-attempts.txt`。

## 发布回归（不带探针）

- 构建：`make -B -j4`，rc=0。
- 无盘 60s：rc=0、`ext2_mounted=1`、`ktest_result=PASS`。
- 带盘 180s：rc=0、`ext2_mounted=1`、`ktest_result=PASS`，串口唯一一条 logd 摘要为 `consumed=256 batches=16 bytes=19095 from=0 after=298 recover=0 failed=0`。
- 读回：`.cursor=298`，日志 257 行 19,095 字节，1 个 `# boot`，尾行 `00000298 ... ERROR service ... give up k-flaky after 3 failures`。

发布路径没有触发恢复（`recover=0`），说明正常游标不落后时不会误抬。

## 64 位与文档

- 64 位内核构建 rc=0。
- `GATE64` 最终 PASS：shell UP、shell SMP2、desktop SMP2 三段全 PASS。
- 前两次门禁失败分别为 HMP 输入把 `date` 打成 `ddate`（`user shell date failed`）和桌面 marker 超时；第三次原镜像复跑 PASS。尝试记录见 `raw/gate64-attempts.txt`。
- `python3 tools/check_docs.py`：`warns=0 errors=0`。

## 原始文件

- `raw/build32-probe.txt`：探针构建。
- `raw/build32-release.txt`：发布构建。
- `raw/smoke32-probe-60.txt`：干净探针 smoke 摘要。
- `raw/serial-probe-60.txt`：探针串口全文。
- `raw/cursor-probe.txt`：探针盘 debugfs 摘要。
- `raw/log-probe.txt`：探针盘当日日志全文。
- `raw/smoke32-probe-attempts.txt`：三次探针 smoke 摘要。
- `raw/smoke32-release-180.txt`：发布带盘 180s 摘要。
- `raw/serial-release-180.txt`：发布带盘串口全文。
- `raw/cursor-release.txt`：发布盘 debugfs 摘要。
- `raw/smoke32-nodisk-60.txt`：无盘 60s 摘要。
- `raw/build64.txt`、`raw/gate64.txt`、`raw/gate64-attempts.txt`：64 位构建与门禁。
- `raw/checkdocs.txt`：文档检查。
- `raw/artifacts.txt`：产物尺寸。
- `raw/code-diff.txt`：本次相对 `be06326` 的代码/文档差异。
