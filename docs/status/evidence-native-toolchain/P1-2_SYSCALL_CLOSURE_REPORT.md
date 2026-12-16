# P1-2：按实测收口 tcc / mini-libc syscall 依赖（已通过）

> 日期：2026-12-16　｜　结论：P1-2 完成。真实 TCC/mini-libc 路径未再出现阻塞性 syscall 缺口，Gate G1 流程连续 10 次编译+运行全通过。

## 实测口径

- P0-2 的 `tcc -v` / 编译 `/bin/hello_tcc.c` / `tcc -run` trace（x232/x235/x236）已覆盖
  `open/read/close/lseek/unlink/ioctl/mmap/munmap/mprotect/brk/arch_prctl/set_tid/writev/exit_group` 等实际命中路径；
  日志中无 `ENOSYS`、`[UNMAPPED-LNX]` 或异常。
- P1-1 期间实际命中并修复的运行阻塞：
  - `waitpid(-1)` any-child 在顶层 dash 上丢失父栈（`process64_up_wait_switch()` 修复，x244）。
  - `writev` 非 socket 路径未真正写 fd，导致 TCC 输出 ELF 为 0 字节（改为逐块委托 `sys_write()`，x244）。
- P0-4 期间补齐并验证：
  - `execve` envp 透传（x252）。
  - 空管道 `read()` 阻塞到写者写入，写端关闭后 EOF（x252）。
- 未观察到额外缺失 syscall；不为未命中的功能做无证据大补全，不在本轮引入新 syscall 面。

## 10 次重复编译与运行（x255）

`/bin/dash /bin/p12_repeat.sh`（脚本见 `tools/probes/p12_repeat.sh`）在同一启动内执行
10 轮：

```sh
/usr/bin/hepu-cc /bin/hello_tcc.c -o /bin/hello_tcc_rN
/bin/hello_tcc_rN
```

结果：

- `P12-REPEAT-START` → `P12-REPEAT-DONE` 完整出现
- `P12_C1=0` … `P12_C10=0`：10/10 编译退出码 0
- `P12_R1=0` … `P12_R10=0`：10/10 运行退出码 0
- `HELLO-NATIVE-OK` 出现 10 次
- 无 `PANIC`、`ENOSYS`、`[UNMAPPED-LNX]`
- 原始日志：`serial_p12_repeat_x255.txt`

## 验收对照

| DoD | 结果 |
|---|---|
| syscall trace 中阻塞项清零或明确有工作区替代 | P0-2 trace 无 ENOSYS/UNMAPPED；P1-1 修复 waitpid/writev；P0-4 修复管道阻塞/envp |
| hello 编译通过且 10 次重复不失败 | x255 编译 10/10、运行 10/10 全成功 |
