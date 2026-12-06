---
title: OPEN-06 service disable 立即停实例与 logfill 写重试证据
status: verified
sys_version: 0.63.0
date: 2026-12-06
owner: kernel
---

# OPEN-06 service disable 立即停实例与日志写重试

## 结论

`service disable` 不再只改持久化字段。当前 boot 中目标服务已 active 时，会先按逆序停掉所有直接/间接依赖它的 active 服务，最后停目标自身；任一 `services_stop` 失败会作为返回值上报。`residentd` 的 `disable-live` 探针验证了“disable 返回 ok 后当前 boot 立即 inactive、`ps` 无进程、配置为 `residentd 0 late`、重启后仍 inactive、重新 enable + 重启恢复 late boot”。`bootsvc` 探针验证了禁用 `network` 后当前 boot 立即只剩 `services=7 active=3 healthy=2`，`network/wifi/bluetooth/gui` 全部 inactive，`audio` 与 `residentd` 保持 active。

`residentd` 日志的偶发单行写失败也做了收口：`log_line` 每次尝试都从 append offset 重写整行，最多 3 次；失败时 ext2 不更新 `i_size`，上次部分写的块对上层不可见，重写不会产生重复行。最终连续 8 次 `resident_data_probe.py` 均 `filled 120 fail=0 err=0`。

## 代码改动

- `kernel/sched/services.c`：`services_disable` 在写配置后逆序扫描 active 服务，用 `svc_depends_on_disabled()` 递归识别依赖者并 `services_stop`，最后停目标自身；每个 stop 打印 `[SERVICES] disable stop: <name> rc=<n>`，返回首个/任一失败码。
- `user/apps/resident/resident.c`：`log_line` 从单次 `SYS_WRITE` + 部分写续写改为“整行重写最多 3 次”。每次先 `SYS_LSEEK(fd, size, SEEK_SET)`，再循环写剩余字节；3 次都失败才置 `g_log_error=7` 并返回 -1。
- `tools/regress/services_config_probe.py`：新增 `disable-live` 模式；`bootsvc` 增加 disable 后当前 boot 的即时停止断言；`MODES` 注册新模式。

## 实测

最终测试镜像 `/tmp/hepu64_disable_live3.img` 含 P1 + P2(`/cfg`, LBA472000/16384) + P3(`/data`, LBA488500/30000)，resident ELF 10,312 字节。

配置探针（`--smp 2`）：

- `--mode disable-live`：PASS。首启 `residentd active healthy`；`service disable residentd` 返回 `ok (rc=0)` 且 `config saved`；当前 boot 立即 `inactive`、`ps` 无 residentd；`/cfg/services.conf` 为 `residentd 0 late`；reset 后仍 inactive、`service list` 为 `enabled=0`；enable + reset 后 late boot 自动恢复 healthy。
- `--mode bootsvc`：PASS。disable `network` 后当前 boot `services=7 active=3 healthy=2`，`network/wifi/bluetooth/gui inactive`，`audio`、`residentd active healthy`；reset 后同样；manual start 被 disabled 守卫拒绝；enable + reset 恢复 `services=7 active=7`。
- `--mode persist`：PASS。residentd stop + disable 跨两次 reset 保持 disabled；enable 后 manual start 可用，再 reset 恢复 late boot 自动启动。
- `--mode corrupt`：PASS。非法配置整份回退默认，`residentd` 仍按默认 late boot。

数据探针（`--smp 2`，同一镜像）：

- `resident_data_probe.py` 连续 8 次 PASS：run5/6/7/8/9/11/12/13，均 `filled 120 fail=0 err=0`；覆盖 fresh boot、同 boot stop->start、QEMU reset 后 P3 日志保留、late 自启、再次 ping。
- `resident_service_probe.py --mode lifecycle`：PASS（start/stop/restart/stop，shell 存活）。

门禁：

- `bash tools/gate64.sh`：PASS（UP shell、SMP2 shell、SMP2 desktop）。
- `bash tools/gate_p15.sh`：PASS（cfg persistence + data write + fsck --fix + accounts/group registry + host e2fsck）。
- 32 位 `make -B -j4`：exit 0，`build_v250/hepu-kernel.bin` 4.0MB。
- `python3 tools/check_docs.py`：`warns=0 errors=0`。
- 64 位内核 bin 1,350,424 字节 / 分区上限 1,376,256 字节，余量 25,832 字节。

## 明确边界

- `log_line` 的整行重试是容错，不是根因修复。底层单块写为何偶发失败仍未完全归因；3 次重试耗尽后返回 `err=7`，不再声称“写失败已根治”。
- 8 次数据探针中有 1 次（run10）在 `service start residentd` 后等待 `[RESIDENT] start` + `[RESIDENT] data link ready` 超时；随后诊断 `service status` 仍为 `active healthy pid=4`、`ps` 有 residentd。该失败发生在 restart 标记等待，不是 `logfill` 写失败；restart 后首次用户态调度的偶发延迟/串口标记丢失仍未单独归因，见 `raw/data-restart-marker-flake.txt`。`lifecycle` 的 start/stop/restart/stop 仍 PASS。
- `service disable` 先写持久化配置，再停实例。若某个 stop 失败，配置仍保持 disabled，目标/依赖者可能短暂停在 `enabled=0` 但 active 的矛盾态，直到再次 stop 或重启；当前只通过日志和返回码暴露，不做事务回滚。
- 32 位主线尚未接 `/cfg` 持久化，`services_save_config/load_config` 是 no-op；32 位 `service disable` 仍只在本 boot 生效。
- 早 BOOT 服务在 `/cfg` 加载点前仍会按默认短暂启动一次，随后由 `services_load_config()` 停掉；`residentd` 是 late boot，不受这个窗口影响。
- 数据链路仍是最小文件轮询 IPC，不是通用 daemon；无 fsync、并发/认证；轮转只保留一代 `.1`。

## 证据文件

`raw/`：

- `disable-live.txt`：residentd disable 当前 boot 立即停止 + 双重启持久化。
- `bootsvc.txt`：network disable 当前 boot 立即停依赖者 + 双重启。
- `persist.txt`、`corrupt.txt`：既有配置探针在最终镜像上的回归。
- `data-logfill.txt`：8 次数据探针摘要与每次 `filled 120` 响应。
- `data-restart-marker-flake.txt`：run10 restart 标记超时的诊断输出（保留为未归因抖动）。
- `lifecycle.txt`：residentd lifecycle 回归。
- `gate64.txt`、`gate-p15.txt`、`build32.txt`、`check-docs.txt`、`sizes.txt`。
- `code-diff.txt`、`diff-stat.txt`：本轮代码改动。

## 代码位置

- `kernel/sched/services.c`：`services_disable()`、`svc_depends_on_disabled()`。
- `user/apps/resident/resident.c`：`log_line()`。
- `tools/regress/services_config_probe.py`：`disable-live` / `bootsvc` / `persist` / `corrupt`。
