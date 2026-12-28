---
title: "修复证据：OPEN-TOOL-CONCURRENCY-01 旧测试/辅助脚本并发隔离（2026-12-29）"
status: active
sys_version: 0.69.1
updated: 2026-12-29
owner: quality
source_of_truth: tools/ext2_meta_guard.sh, tools/hepu_qemu_boot.sh, tools/mount_full_test.sh, tools/quick_run.sh, tools/regression.sh, tools/regress32.sh, tools/regress_linux.sh, tools/run_hepu.sh, tools/stress_long.sh, tools/start_qemu.sh
---

# 修复证据：`OPEN-TOOL-CONCURRENCY-01`（P3，旧测试/辅助脚本全局 pkill 与固定 /tmp 路径）

## 1. 问题与根因

- `docs/status/OPEN_BUGS.md` 记录 10 个脚本含全局进程匹配：`tools/check32.sh`（用户未提交 WIP，按红线不触碰）以及 `tools/ext2_meta_guard.sh`、`tools/hepu_qemu_boot.sh`、`tools/mount_full_test.sh`、`tools/quick_run.sh`、`tools/regression.sh`、`tools/regress32.sh`、`tools/regress_linux.sh`、`tools/run_hepu.sh`、`tools/stress_long.sh`；本轮按同一模式扫描又发现漏列的 `tools/start_qemu.sh`（`pgrep -c qemu-system` + `/tmp/hmon.sock` 等）也一并修复。
- 根因：这些旧 helper 按单实例假设编写：启动前 `pkill -f`/`pkill -9 -x qemu-system-*`/`pkill -f mini_nat_proxy` 清场，用 `pgrep` 取第一个匹配 PID，固定 `/tmp/hmon.sock`、`/tmp/hserial.log`、`/tmp/meta_guard*` 等路径；并发时可能误杀别的 agent/宿主 QEMU、取错 pid 或互相覆盖串口/QMP/磁盘文件，违反 `docs/status/VM_INSTANCES.md` 硬禁止。
- 另发现旧 `tools/ext2_meta_guard.sh` 的 `debugfs clrb` 在本机 e2fsprogs 1.46.5 不存在（命令错误被重定向吞掉，实际没有清零位图，单跑停在“没有看到预期的位图差异”）；已改为真实 `debugfs freeb`，并把随之暴露的 32 位内核对抗失败登记为 `OPEN-TOOL-METAGUARD-01`（P3，不伪装通过）。
- 顺带修正 `tools/run_hepu.sh` 用 `nc -U` 写 monitor 后不退出导致脚本挂住的问题（改 Python unix socket 发 `screendump` 即关闭）。

## 2. 修复内容

- 9 个旧脚本 + 新发现 `tools/start_qemu.sh`：
  - 每次运行 `mktemp -d "${TMPDIR:-/tmp}/hepu-*.XXXXXX"` 独立目录，磁盘/串口/monitor/OVMF vars/临时脚本/编译日志全部放本轮目录；`HEPU_KEEP_RUN=1` 可保留目录（`hepu_qemu_boot.sh` 另支持 `HEPU_KEEP_QEMU=1` 保留 QEMU）。
  - 删除全部 `pkill`/`pgrep`/`killall`；QEMU/代理只按本次 `$!` 或自己的 pidfile/daemonize pid 精确终止；`trap cleanup EXIT INT TERM` 用 `CLEANED` 幂等保护，超时由自建 deadline 轮询加 TERM→KILL 回收（不再依赖 `timeout` 或按名字匹配）。
  - `regress_linux.sh` 的 OVMF vars 复制到本轮目录，串口/pid 文件独立；`regress32.sh` 串口独立；`stress_long.sh` 构建/压测日志独立；`regression.sh` 的 monitor/serial 独立并用参数传给 `tools/vgaread.py`。
  - `hepu_qemu_boot.sh`、`quick_run.sh`、`run_hepu.sh` 支持 `HEPU_IMG` 复用已有镜像并用 `snapshot=on` 只读启动；`quick_run.sh`/`run_hepu.sh` 通过 `HEPU_QEMU_DATADIR` 兜底旧 `tools/firmware` 缺失时的 QEMU datadir；`quick_run.sh`/`run_hepu.sh` 的 NAT 代理改为动态端口并写自己的 pid 文件，`HEPU_CLEANUP=1`/退出时只回收自身 QEMU+NAT。
- 支撑工具：
  - `tools/mini_nat_proxy.py`：`LISTEN_PORT` 改读 `HEPU_NAT_PORT`（默认 4000 保持兼容），日志路径改读 `HEPU_NAT_LOG`（默认空，不再写固定 `/tmp/nat.log`）。
  - `tools/vgaread.py`：支持可选 monitor socket 路径参数（缺省仍 `/tmp/hmon.sock` 兼容旧调用），`regression.sh` 传本轮路径。
  - `tools/ext2_meta_guard.sh`：`debugfs clrb`→`debugfs freeb`；运行目录改为 mktemp。
- 未改内核/用户态/UEFI 源码；未触碰 `tools/check32.sh` 与其他 drvupd WIP；未 push。

## 3. 验证

- 静态扫描（`before-scan.txt` / `after-scan.txt`）：修复前 HEAD 的 10 个脚本（9 个旧脚本 + `start_qemu.sh`）命中 62 行 `pkill/pgrep/killall|/tmp/`；修复后同 10 个脚本 0 命中；`after-repo-scan.txt` 全仓 `tools/*.sh`/`*.py` 剩余可执行命中仅 `tools/check32.sh`（WIP 未动，另立 `OPEN-TOOL-CONCURRENCY-CHECK32-01`）及注释/证据文本。
- 语法检查（`syntax.txt`）：10 个 `.sh` 全部 `bash -n` OK（含 `run_concurrency.sh`），`mini_nat_proxy.py`/`vgaread.py` `py_compile` OK。
- 两路并发实跑（`run_concurrency.sh`，结果见 `concurrency-summary.txt`）：
  - `mount_full_test.sh` ×2：两路均 `rc=0`、`MOUNT-FULL: PASS`，独立运行目录（两路各建盘、各自 QEMU 退出），日志 `mount-a.txt`/`mount-b.txt`。
  - `hepu_qemu_boot.sh --sec 5` ×2：两路均 `rc=0`、`QEMU 存活`，QEMU pid 不同且结束后均已被脚本回收（`boot-a.txt`/`boot-b.txt`），独立 run_dir/monitor/serial。
  - `run_hepu.sh 2` ×2：两路均 `rc=0`、`截图 OK`，动态 NAT 端口不同（36379/42361）、QEMU pid 不同且退出后均不在，各自保留独立运行目录和截图（`runhepu-a.txt`/`runhepu-b.txt`）。
  - `quick_run.sh` ×2（`HEPU_CLEANUP=1`）：两路均 `rc=0`、`QEMU 已启动`，NAT 端口不同（40126/40128）、代理/QEMU pid 不同且均已按自身 pid 回收（`quick-a.txt`/`quick-b.txt`）。
  - 无关进程哨兵：并发前启动两个与 QEMU 同名的 `sleep` 哨兵（`qemu-system-i386`、`qemu-system-x86_64` 路径名），全部两路并发结束后哨兵仍存活，证明脚本未做全局进程匹配/清理；随后按哨兵自身 pid 回收。
- 单跑补充：`tools/ext2_meta_guard.sh` 修正 `freeb` 后实际注入 32 个元数据块位，单跑在 `build_v250/kernel.elf` 上出现 `[IDE] write: flush FAIL st=0x000000C0`、`[IDE] selftest: write last-sector FAIL`、`[EXT2] selftest: mount FAIL`、`META-GUARD: FAIL`（`ext2-metaguard-result.txt`、清洗后的串口 `ext2-metaguard-serial.txt`）；按 `OPEN-TOOL-METAGUARD-01` 登记，不计入通过，也不把旧 `clrb` 未实际注入时的失败当作通过。

## 4. 证据文件

- `before-scan.txt` / `after-scan.txt` / `after-repo-scan.txt`：修复前 HEAD 对照、修复后目标脚本 0 命中、全仓残余扫描。
- `fixed.diff`：12 个工具文件的完整差异（逐文件可从 Git 查看）。
- `syntax.txt`：`bash -n` 与 `py_compile` 输出。
- `run_concurrency.sh`、`concurrency-summary.txt`、`mount-{a,b}.txt`、`boot-{a,b}.txt`、`runhepu-{a,b}.txt`、`quick-{a,b}.txt`：两路并发实跑脚本与原始输出。
- `ext2-metaguard-result.txt` / `ext2-metaguard-serial.txt`：顺带修正 `freeb` 后的单跑失败证据（登记新开放项）。

## 5. 状态与边界

- `OPEN-TOOL-CONCURRENCY-01` 的非 WIP 部分已关闭；WIP 文件 `tools/check32.sh`（含 `pkill -9 -x qemu-system-i386` 与固定 `/tmp/c32.qmp`/`/tmp/c32.ser`）按红线未触碰，已拆为 `OPEN-TOOL-CONCURRENCY-CHECK32-01`（P3）待 WIP 收口后修复。
- 顺带发现并登记 `OPEN-TOOL-METAGUARD-01`（P3）：修正 `clrb`→`freeb` 后 `ext2_meta_guard.sh` 在 32 位 `build_v250/kernel.elf` 启动时 IDE/ext2 selftest 失败，尚未定位根因；原脚本 `clrb` 无效导致注入为空的问题已修，但不得据此声称元数据保护对抗通过。
- 未全量实跑的旧脚本：`stress_long.sh`（需 30 分钟默认时长/32 位长稳构建）、`regression.sh` 与 `start_qemu.sh`（仓库当前缺 `build/ext2disk.img` 旧夹具）、`regress_linux.sh`（会重建 64 位 `BOOT_SELFTEST=1` 内核并走旧 `shots/.mkimg.sh`）只做了语法/静态与路径隔离核对；已实跑覆盖的 4 个脚本均给出两路并发原始输出。未重建产品镜像、未跑 64 位/32 位全量门禁、未 push；主工作区 drvupd WIP 与 `docs/README.md` 未暂存未提交。
