# 代码卫生续查取证（2026-12-28，第二轮）

基线与范围：本地 `main` commit `454d8c1e` 的 `git archive` 干净副本（不含未提交 drvupd WIP），在
`/tmp/hepu-hygiene-check` 从零构建；本轮只做静态检查、干净构建和文档链接修复，未跑 QEMU、未改产品源码。

## 干净构建结果

| 目标 | 命令 | 结果 | 产物 |
|---|---|---|---|
| 64 位内核 | `make -C kernel/arch/x86_64 -j2` | rc=0，0 error / 26 warning | `build_x86_64/hepu-kernel64.bin` 1,064,952 B，sha256 `0a3db8b50f102c0e19b574a5bbed9ec440329cb93958c81ce54e5ff30402cb2e` |
| 64 位用户态 | `make -C user -j4` | rc=0，0 error / 3 warning | `user/build/udesk64.elf` 等 |
| 32 位内核 | `make -j2`（仓库根） | rc=0，0 error / 99 warning | `build_v250/hepu-kernel.bin` 1,950,516 B，sha256 `8cfc5cd6e0164ad02da09db868790907a9d3db8a123972b9e47da98783d5bdc3` |

注意：上一轮报告里的“0 error / 0 warning”是工作区增量构建（无重编）结果；从零构建 64 位内核有 26 条告警、
用户态 3 条告警，已登记 `OPEN-BUILD-WARN-01`。32 位内核本轮仅确认可编译，未启动 QEMU。

## 门禁（干净副本）

- `python3 tools/check_stage2_bss.py build_x86_64/hepu-kernel64.elf`：6/6 PASS（`__bss_end=0x02f92d80`，
  `kheap_end=0x02d9c000`，`PT_BASE=0x3100000`）。
- `python3 tools/check_boot_layout.py`：`[BOOT-LAYOUT] OK: constants consistent`。
- `python3 tools/audit_layout.py --no-write`：`errors=0`，2 条 INFO 平行实现（`boot/acpi.c`、`sched/smp.c`）。

## 本轮确认的产品代码问题（只登记，未修）

1. `OPEN-FS-RENAME-01`（P1）：`kernel/arch/x86_64/ext2_64.c:2638/2652` 用无长度检查的 `strcpy` 把 basename
   拷进 `old_name[128]`/`new_name[128]`；`SYS_RENAME` 路径上限 256（最多 254 字节），ext2 名字可达 255，
   128 字节以上 basename 可造成内核栈溢出。
2. `OPEN-SVC-DESC-01`（P2）：`kernel/sched/services.c` 两处 `strcpy(def.description, ...)` 写入超过
   `SERVICE_DESC_LEN=64` 的字面量（83 / 92 字节含 NUL 分别 84 / 93），覆盖相邻字段；`svc-probe` 分支未重置
   `status_func`，在 `hepu.svcprobe=1` 时可能调用被覆盖的指针。`services-layout.txt` 为宿主 gcc 输出的字段偏移。

告警摘要见 `build-64-warnings.txt`、`build-user-warnings.txt`、`build-32-warnings.txt`；门禁原始输出见 `checks.txt`。
