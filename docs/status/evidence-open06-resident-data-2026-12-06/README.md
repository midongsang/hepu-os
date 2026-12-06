---
title: OPEN-06 residentd 文件请求/响应数据链路证据
status: verified
sys_version: 0.63.0
date: 2026-12-06
owner: kernel
---

# OPEN-06 residentd 文件请求/响应数据链路

## 结论

`/bin/resident.elf` 已从“只打印 tick 的探针”升级为最小用户态 daemon，具备真实外部输入与输出路径：

- 请求：`/data/resident.in`，shell 用 `write` 写入单行命令；
- 响应：`/data/resident.out`，处理完请求后重写；
- 日志：`/data/residentd.log`，记录 start、heartbeat、每次请求；
- 命令：`ping` / `status` / `events` / `echo:<text>`，未知命令返回 `error unknown`；
- `events` 读取内核 `/hepu_events.log`，最多 4096 字节，返回行数；
- 请求文件处理后删除；响应先 `unlink` 再创建，避免 ext2 不截断留下旧尾巴。

`tools/regress/resident_data_probe.py` 最终 PASS，覆盖：

1. fresh boot late 自启 `residentd active healthy`；
2. `ping` -> `pong tick=5`；
3. `status` -> `status tick=6 data=ok`；
4. `events` -> `events lines=35`；
5. `echo:hello` -> `hello`；
6. `/data` 只剩 `residentd.log` 与 `resident.out`，`resident.in` 已被消费；
7. 同一 boot `service stop residentd` -> `service start residentd`，新 pid=5，日志追加第二个 `[residentd] start`，再 ping 成功；
8. QEMU `system_reset` 后 `/data/residentd.log` 保留，residentd 再次 late 自启，日志出现第三个 `[residentd] start`，再 ping 成功；
9. 重启后 `service status residentd` 仍 `active healthy`。

原始串口/工作目录证据见 `raw/`。

## 根因修复：AP per-CPU 内核栈 16KB 溢出到 pmm64

数据链路首次跑通后，同 boot stop->start 连续报 `[PROC64] Failed to allocate stack`，随后用户页表也建不出来。`meminfo` 出现 `Total: 0 MB (0 pages)`、`Free: 0 MB`，但 fresh boot 的 residentd 又能启动，说明不是真的没内存，而是 pmm 管理结构被踩。

定位过程：

- fresh boot 直接打印 `pmm64_get_detailed_stats()`：`total=0x3FFE0000 free=0x3C62A000`；
- 数据写入后再 start：同一调用变成 `total=0 free=0 alloc=0`；
- BSS 布局显示 `pmm64` 管理结构紧邻 `per_cpu_kstack[0]` 的低地址侧；
- AP residentd 在 ext2 写入 + 串口输出路径上栈深度超过 16KB，栈向下写穿 `per_cpu_kstack[0]`，把相邻的 `pmm64` 清零；
- 把 `PER_CPU_KSTACK_SIZE` 从 16384 扩到 65536 后，pmm 统计恢复为 `Total: 1023 MB / Free: 964 MB`，同 boot stop->start 与 reboot 均通过。

没有保留“只让 BSP 跑内存压力扫描”的临时守卫；最终版本 `sys_sleep()` 仍保持原有 `mem_pressure_tick()` 行为，根因由栈尺寸修复解决。

## 明确边界

- 这是文件轮询式最小数据链路，不是通用 IPC/共享内存/daemon 调度协议；请求串行处理，一次一个请求文件。
- 请求行最多 96 字节；响应最多 128 字节；`events` 最多扫 4096 字节。
- `residentd.log` 超过 8192 字节会从头覆盖，尚无轮转；没有 fsync，reboot 持久性测试前显式执行了 `sync`，不覆盖掉电原子性。
- `/data` 缺失时 daemon 降级为纯 ticker，并每 10 tick 重试日志；不会把缺盘说成成功。
- `SYS_LSEEK` 的 `SEEK_END` 当前不是文件尾语义；日志追加用顺序读统计 `file_size()` 后 `SEEK_SET`，属于绕行而不是修 syscall。
- 没有认证/权限隔离；任何能写 `/data/resident.in` 的 shell 用户都能驱动 daemon。
- 数据链路不等于通用服务健康：`service status` 的 healthy 仍主要表示线程/用户进程存活，不是“最后一条请求已处理”。

## 验证矩阵

| 项目 | 结果 |
|---|---|
| `resident_data_probe.py` | PASS（fresh ping/status/events/echo、同 boot restart、reboot persistence，数据写入后 pmm 统计非零守卫通过） |
| `resident_service_probe.py --mode lifecycle` | PASS（start/stop/restart/stop，shell alive） |
| 64 位 `gate64` | PASS（serial shell UP/SMP2 + desktop SMP2） |
| `gate_p15` | PASS（cfg persistence + data write + fsck --fix + accounts/group registry + host e2fsck） |
| 32 位 `make -j4` | PASS（exit 0，`build_v250/hepu-kernel.bin`） |
| `check_docs.py` | PASS（warns=0 errors=0） |

## 关键串口摘录

```text
[RESIDENT] data link ready
write /data/resident.in ping
[RESIDENT] request ping
pong tick=5

service stop residentd
[SVC] stop residentd: ok (rc=0)
service start residentd
[PROC64] Created process: residentd (pid=5, prio=2)
[RESIDENT] data link ready
pong tick=5

(system_reset)
[RESIDENT] data link ready
service status residentd
residentd  active  healthy  enabled=1 restarts=0 pid=4
```
