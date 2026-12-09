# OPEN-05：日志 append+cursor 原子性结论（2026-12-09）

## 结论

**不把日志 append 与 `.cursor` 做成一个物理单事务。** 日志文件本身是提交记录，
`.cursor` 是可从日志重建的派生检查点；只要写序和恢复规则守住，崩溃不会造成
“游标已前进、日志却缺一段”的静默丢日志。

当前保证：

1. **不静默丢完整记录**：`.cursor` 只在日志批次 `fsync` 成功后才推进；
2. **游标不越过半行**：启动恢复只统计以 `\n` 结尾的完整记录，文件尾半行不推进游标；
3. **游标不会因覆盖写窗口消失**：先写 `.cursor.tmp` 并 `fsync`，再删旧 `.cursor`、`rename`；
   启动读正式名与 `.cursor.tmp` 的最大值；
4. **重复窗口有界**：崩溃最多重放最后一批（32 位每批最多 16 条；64 位整文件提交）或最后一条；
5. **语义是 at-least-once，不是 exactly-once**。

明确不保证：

- 不是单事务、不是零重复；ext2 没有 journal，append 日志 inode 与 cursor inode 无法原子提交；
- 文件尾可能留下一条半截记录；`repair_tail()` 只补换行，不截断旧内容，随后同一 seq 会完整重放，
  因此日志里可能出现“半截残片 + 完整记录”；
- 不做分钟级掉电注入矩阵；本轮结论来自写序与恢复代码路径，不是故障注入统计。

## 当前写序

32 位 `logd32` 每批：

1. `append_whole(log, batch)`：`O_APPEND` 写完整批，关闭前 `fsync`；
2. `write_cursor()`：先 `write_whole(.cursor.tmp)` 并 `fsync`；
3. `unlink(.cursor)`；
4. `rename(.cursor.tmp, .cursor)`；
5. 下一批。

64 位 `logd` 日志本身走整文件两阶段提交（`tmp` 写完 `fsync`，`current -> .old`、
`tmp -> current`、删 `.old`），cursor 同样走上述 `.cursor.tmp` + rename。

启动：

1. `read_cursor()` 取 `.cursor` 与 `.cursor.tmp` 的较大值；
2. `recover_cursor_from_log()` 扫当天日志，必要时补扫前一天；
3. 只接受换行结束的完整行；最后一条完整 seq 大于游标时抬游标并立即落盘；
4. `repair_tail()` 给文件尾半行补换行，下一批从旧游标重放。

## 崩溃窗口

| 崩溃点 | 盘上状态 | 下次启动 | 结果 |
|---|---|---|---|
| 日志 append 前 | 旧日志、旧游标 | 从旧游标重放本批 | 无丢；可能重复本批 |
| append 写完、fsync 前 | 可能无本批，或完整前缀，或半行 | 只认完整行；半行不抬游标，补换行后重放 | 完整前缀不重复；半行留残片，本批剩余重放 |
| append fsync 后、cursor 写前 | 完整本批、旧游标 | 尾部扫描抬到本批最后 seq | 无丢、无重复 |
| `.cursor.tmp` 写到一半 | 旧游标 + 可能半截 tmp | 读 max；半截数字不会大于旧游标，日志扫描兜底 | 无丢 |
| tmp fsync 后、unlink 前 | 旧游标 + 完整 tmp | 读 max 取 tmp | 无丢 |
| unlink 后、rename 前 | 正式名缺失 + 完整 tmp | 读 max 取 tmp | 无丢 |
| rename 后 | 新游标 | 直接使用 | 完成 |

旧实现的风险点：

- 32 位 `write_cursor()` 先 `unlink(.cursor)` 再 `append_whole()`，掉电落在两步之间会让游标
  彻底消失，下次启动 `after=0`，而 `recover_cursor_from_log()` 对 `after==0` 直接返回 0，
  已落盘日志可能被整段重放；
- 32/64 `recover_cursor_from_log()` 在 EOF 也调用 `scan_log_line()`，文件尾半行只要已经写出
  `seq ` 就会被当成完整记录推进游标；`repair_tail()` 补换行后这条 seq 不再重放，形成静默缺条。

这两点已由 `8fec1fb` 修掉。`.cursor.tmp` 的存在也让“正式名缺失”不再是 `after=0`。

## 为什么不做单事务

可选方案：

1. **WAL/journal 文件**：日志批次与 cursor 写进同一提交记录，启动重放。需要新事务格式、
   校验、回滚与 fsck 协同，超出 M66 范围。
2. **整文件重写 + rename**：64 位日志已这么做，但 32 位流式追加每批重写整文件会放大写放大；
   而且 cursor 仍是第二个 inode，除非把 cursor 嵌进同一文件。
3. **把 cursor 嵌进日志尾部**：等价于现在的“从日志尾部推导游标”，不需要额外事务；
   当前 `recover_cursor_from_log()` 已是这个模型。

因此选择 3：**日志是唯一真相，cursor 是缓存**。这不是“没有结论”，而是明确接受
at-least-once，并把重复窗口压到“最后一批/最后一条”，换取不引入 journal 的复杂度。

## 边界

- 远程 syslog 队列仍是 at-least-once（可能重复），与本项无关；
- `repair_tail()` 不截断半截记录；读取方需容忍文件尾/崩溃点的半行；
- 本次未做掉电注入夹具；全量门禁只证明正常路径不回归；
- 32 位每批 16 条、64 位单次最多 `LOGD_MAX_PULL` 条，重复窗口按批大小有界。

## 验证

- `8fec1fb` 后 32/64 构建 0 error；
- `tools/gate.sh` 全量 PASS：32 位构建、VFS 写读、p3-security 2/2/0、KUnit 3 次、`GATE64` 三段、布局审计；
- 同一轮全量门禁首次在 ACPI/SMP 初始化阶段出现一次 QEMU 启动挂起（未进用户态），
  单独 `gate64` 复跑 PASS、第二次全量门禁 PASS；该次挂起不作为 logd 结论的证据，保留为启动偶发观察项。
- 最终源码重建镜像 `hepu64_m66_final.img`（268435456 B，
  `sha256:42c7b8ff144b1a9dbc7ba1c03f3748d49658da1f8fe1fc1654ba1ca383f65351`）
  连续 3 次 `gate64` PASS。
