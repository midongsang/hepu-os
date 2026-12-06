---
title: OPEN-06 /cfg/services.conf 启停策略持久化证据
status: verified
sys_version: 0.63.0
date: 2026-12-06
owner: kernel
---

# OPEN-06 服务启停策略持久化

## 结论

64 位主线的 `service enable/disable` 现在会把启用状态和默认启动策略写入 `/cfg/services.conf`，并在下一次启动的 `/cfg` 挂载后加载。`residentd` 的默认 late boot 保持不变：禁用后重启不再自动拉起，重新启用后重启恢复 late boot 自动启动。BOOT 服务也做了同样验证：禁用 `network` 后，`network` 和依赖它的 `wifi/bluetooth/gui` 在重启后的最终状态都是 inactive；重新启用后恢复 7 个服务全部 active。配置损坏时整份拒绝并回退注册默认，不会半套应用。

## 配置格式与写入

`/cfg/services.conf` 是纯文本，一行一个服务：

```text
# HepuOS service policy v1: <name> <enabled 0|1> <boot|late|demand|manual>
network 1 boot
audio 1 boot
wifi 1 boot
bluetooth 1 boot
gui 1 boot
residentd 0 late
heartbeat 1 manual
```

- `enabled` 是跨重启开关；`policy` 是该服务的默认启动策略。
- `residentd` 不允许写成 `boot`：它依赖 `process64_init`，配置文件把它拉回早 BOOT 会被判为非法配置。
- 写入先写 `/cfg/services.conf.tmp`，删除旧正式文件后再 rename；rename 失败则回退直接写正式文件。掉电窗口内最多丢正式文件，下一 boot 回退默认，不会把半截文件当有效配置。
- 文件缺失 = 注册默认；格式错误/未知策略/缺字段 = 整份拒绝，回退默认。

## 启动时序

`services_init()` / `services_start_boot()` 仍在 64 位启动序列很早的位置执行，早于 `/cfg` 的自动 mkfs 与多实例挂载。因此：

- `services_load_config()` 放在 P2/P3 挂载循环之后、`services_start_boot_late()` 首次空闲轮询之前。
- 早 BOOT 服务已经按默认启动过；配置加载后会把 `enabled=0` 的服务以及直接/间接依赖它的服务按逆序停掉，保证 `service list` 的最终态是 inactive，不是 enabled=0 但 active。
- 由于 `services_start_boot()` 仍早于本加载点，BOOT 服务每次启动会先按默认短暂启动一次，随后由 `services_load_config()` 停掉；最终态 inactive。递归 `services_start()` 的 disabled 守卫会阻止后续依赖链绕过开关；重新启用后下一次启动恢复正常。
- `residentd` 不在早 BOOT 路径，配置加载发生在 late boot 之前，所以禁用后不会先起再停。

## 实测

探针 `tools/regress/services_config_probe.py` 用 QEMU monitor `system_reset` 在同一次 QEMU 进程里保留 snapshot overlay，完成两次重启：

- `--mode persist`：首启 residentd active healthy；stop + disable 后写 `residentd 0 late`；reset 后 `inactive unknown enabled=0`，`ps` 无 residentd；enable 后写 `residentd 1 late`，reset 后 late boot 自动 active healthy。PASS。
- `--mode corrupt`：写一行非法配置；reset 后文件仍在，但启动日志出现 `[SERVICES] config invalid`，residentd 回退默认 `enabled=1` 并 late boot active。PASS。
- `--mode bootsvc`：disable network -> reset 后 `services=7 active=3 healthy=2`，network/wifi/bluetooth/gui inactive，audio/residentd/heartbeat active；`service start network` 被 `start refused: network disabled` 拒绝；enable network -> reset 后 `services=7 active=7 healthy=2`。PASS。

既有回归（同一提交、`/tmp/hepu64_gate.img`）：

- `resident_service_probe.py --mode autostart/lifecycle/recover/desktop --smp 2`：全 PASS。
- `--mode refuse --smp 1`：PASS（`code=-3`，shell 存活）。
- `--mode stress --smp 2`，40 轮：PASS（无槽耗尽）。
- `bash tools/gate64.sh`：UP/SMP2 shell + SMP2 desktop 全 PASS。
- `bash tools/gate_p15.sh`：PASS。
- 32 位 `make -j4`：exit 0。
- `python3 tools/check_docs.py`：`warns=0 errors=0`。
- 64 位内核 bin 1,349,592 字节 / 分区上限 1,376,256 字节，余量 26,664 字节。

## 明确边界

> 本文件记录 2026-12-06 当时的语义。后续同日子项已把 `service disable` 补成立即停当前 active 实例及依赖者，见 `../evidence-open06-service-disable-2026-12-06/README.md`；下面第 2 条只适用于本证据对应的旧提交。

- 32 位主线尚未接 `/cfg` 持久化，`services_save_config/load_config` 是 no-op；32 位 `service disable` 仍只在本 boot 生效。
- `service disable` 只改持久化字段，不立即停止当前 active 实例；要立即停用需再 `service stop`。重启后配置加载会停掉 disabled 服务及依赖者。早 BOOT 服务在配置加载前会短暂启动一次，随后被停掉。
- 配置写入是“临时文件 + 删旧 + rename”，不是 fsync 保证的掉电原子事务；掉电可能丢正式文件并回退默认。
- 配置文件按整表重写，不保留未知服务的行（加载时忽略未知服务，写回时只写当前已有服务）。
- 没有独立命令修改 `policy`；目前只能通过 enable/disable 使用注册默认策略，或手工编辑配置文件。
- 只验证 2 CPU；`residentd` 仍是 ticker，不是业务数据链路。

## 证据文件

`raw/`：

- `persist.txt`、`persist-serial.txt`：residentd 禁用/启用跨重启。
- `corrupt.txt`、`corrupt-serial.txt`：损坏配置回退默认。
- `bootsvc.txt`、`bootsvc-serial.txt`：network 禁用/启用及依赖者停止。
- `config-defaults.txt`：无 `/cfg/services.conf` 时使用默认。
- `gate64.txt`、`gate-p15.txt`、`build32.txt`、`check-docs.txt`、`build64-size.txt`。
- `resident-probes.txt`：既有 residentd 探针结果摘要。

## 代码位置

- `kernel/sched/services.c`：`service_default_policy[]`、`services_save_config()`、`services_load_config()`、`svc_all_deps_enabled()`、`svc_depends_on_disabled()`、disabled 启动拒绝、boot 依赖过滤。
- `kernel/include/services.h`：`services_load_config()` / `services_save_config()` 声明。
- `kernel/kernel_main_64.c`：`/cfg` 挂载后调用 `services_load_config()`。
- `tools/regress/services_config_probe.py`：`persist|corrupt|bootsvc` 三种模式，`--prepare-from` 可自动给单分区测试镜像补 ext2 P2。
