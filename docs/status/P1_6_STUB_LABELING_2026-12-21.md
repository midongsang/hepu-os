---
title: "P1-6 执行结果：32 位桩模块诚实标注（2026-12-21）"
status: active
updated: 2026-12-21
owner: status
---
# P1-6 执行结果：32 位桩模块诚实标注（2026-12-21）

对应整改项：`docs/planning/EXTERNAL_REVIEW_REMEDIATION_2026-12-21.md` 第 6 条（P1-6）。
只影响 32 位内核（`kernel/arch/x86_64/Makefile` 不编译这三个文件）。

## 改动

- `kernel/sched/ai.c`：
  - 文件头标注 `STUB / 桩模块（仅 32 位内核编译）`，明确不加载模型文件、不做真实推理、
    不提供 NNAPI/语音后端。
  - `ai_init()` 不再打印 `AI subsystem init done`，改为
    `[AI] STUB: AI subsystem not implemented (simulation state only, no models loaded)`；
    `gpu_acceleration` 置 0（无真实 GPU 后端）。
  - `ai_load_model()` 不再丢弃 `path` 后伪造 `loaded=1`，改为记录拒绝日志并返回 `-95`
    （`-ENOTSUP`，内核 freestanding 无 `errno.h`）；`model_count` 保持 0。
- `kernel/sched/enterprise.c`：
  - 文件头标注 `STUB / 桩模块（仅 32 位内核编译）`，明确 MDM/VPN/工作资料隔离/证书/
    合规/远程管理仅维护内存状态。
  - `enterprise_init()` 改为 `[ENT] STUB: enterprise features not implemented (local simulation state only)`。
- `kernel/sched/distributed.c`：
  - 文件头标注 `STUB / 桩模块（仅 32 位内核编译）`，明确不进行网络发现、节点连接、
    容器调度或真实 DFS。
  - `distributed_init()` 改为
    `[DIST] STUB: distributed system not implemented (simulation state only, no nodes joined)`。
  - `dist_cluster_join()` 不再伪造节点并置 `NODE_STATUS_READY`，改为记录拒绝日志并返回
    `-95`（`-ENOTSUP`）；`node_count` / `ready_nodes` 保持 0。
- 三个模块的 STUB 关键日志同时写入 `vga_puts`（界面）与 COM1 串口，便于启动日志与 CI
  取证；未改动任何调用方（`init_sequence.c` 仍调用 init 函数，忽略返回值）。

## 验证

- 32 位内核 `make -j2` 构建成功（`build_v250/hepu-kernel.bin`）。
- 正常启动 32 位内核（QEMU i386，25 秒截断）串口实际输出（`stub_serial.txt`）：
  - 3 次 `[AI] STUB: load model rejected (ENOTSUP)`，随后
    `[AI] STUB: AI subsystem not implemented (simulation state only, no models loaded)`；
  - `[ENT] STUB: enterprise features not implemented (local simulation state only)`；
  - 4 次 `[DIST] STUB: join rejected (ENOTSUP)`，随后
    `[DIST] STUB: distributed system not implemented (simulation state only, no nodes joined)`。
- 32 位 KUnit 回归：**56 套件 / 629 通过 / 0 失败 / 6 跳过 / `[KTEST] RESULT: ALL PASS`**
  （`kunit32.log`）。
- 无新增编译告警；`kernel/arch/x86_64/Makefile` 未引用这三个文件，64 位不受影响。

## 顺带修复：CI 32 位干净构建并行竞态

- 推送后查询 GitHub Actions 发现本条及前一条提交（含未改 32 位构建的 `9c07612`）均卡在
  `Build 32-bit kernel (KUnit target)`：`Fatal error: can't create build_v250/arch/x86/interrupt.o:
  No such file or directory`。根因是根 `Makefile` 的 `all: dirs $(KERNEL_BIN)` 在 `make -j`
  下不保证 `dirs` 先于目标文件编译；本地因 `build_v250/` 早已存在而没暴露。
- 第一次修复只加了 `$(OBJS): | dirs`，但该规则写在 `all:` 之前，GNU make 把
  `$(OBJS)` 的第一个目标当成默认目标，CI 只编了 `boot.o` 就退出（仍失败）；
  随即补 `.DEFAULT_GOAL := all`。
- 最终修复：`Makefile` 增加 `$(OBJS): | dirs`（仅顺序依赖）并显式设置 `.DEFAULT_GOAL := all`。
- 验证：用 `git archive HEAD | tar -x` 在 `/tmp/p16_ci_sim` 建立无构建目录的干净副本，
  覆盖工作树 `Makefile` 后执行 `make -j8`：一次构建成功，生成
  `build_v250/kernel.elf`（2,143,632 B）与 `build_v250/hepu-kernel.bin`（1,945,612 B），
  0 个 Error。
- 随后在线 CI 越过目录问题，但暴露第二处基线差异：CI 的新版 GCC 默认 C23 下
  `kernel/include/types.h` 的 `typedef uint8_t bool;` 报
  `error: two or more data types in declaration specifiers`（本地 GCC 11 默认 gnu17 不报）。
  修复：32 位 `CFLAGS` 显式加 `-std=gnu11`（与 64 位内核一致）。已在干净副本重跑
  `make -j8` 成功（`clean_parallel_build_check.txt`）。
- 在线 CI 再次越过编译标准后，又暴露第三类新版 GCC 行为差异：32 位 `inl`/`outl`
  内联汇编使用 `"Nd"` 约束；32 位端口 IO 没有“32 位立即端口”编码，新版 GCC 对常量或
  `uint32_t` 形参可能选立即数/非 `dx` 寄存器，汇编报 `operand type mismatch for 'out'/'in'`。
  修复：`kernel/gfx/bochs_dispi.c`、`kernel/drivers/ide_dma.c` 以及同样写法的
  `audio/ac97.c`、`drivers_real.c`、`pci.c`、`rtl8139.c`、`usb/uhci.c`、`usb.c`、
  `gfx/gfx_virtio.c` 的 `inl`/`outl` 端口操作数统一改为 `"d"((uint16_t)(port))`
  （x86 端口指令固定用 16 位 dx）。干净副本重新 `make -j8` 成功并生成 `kernel.elf`，
  本地 32 位 KUnit 重新通过（56 套件 / 629 通过 / 0 失败 / 6 跳过，`kunit32.log` 已更新）。
- 以上本地验证均未冒充 GitHub Actions 结果。修复全部推送后，在线 CI run `50770062793`
  （head `fd3d2a1`）为 `completed / success`，包括 32 位构建、32 位 KUnit、单盘镜像打包、
  64 位 QEMU 冒烟及 P1-5 的 host 自测与时区/锁屏冒烟两步，全部通过（`ci_success.txt`）。
  过程中共修复 3 类 CI 基线问题：32 位并行构建目录/默认目标、GCC 默认标准差异、
  `inl`/`outl` 端口内联汇编约束。

## 限制

- 三个模块仍保留占位 API 函数与内存结构（供现有 32 位菜单/界面枚举），本轮只做诚实标注
  与阻断 `ai_load_model` / `dist_cluster_join` 的假成功，不实现真实 AI/企业 MDM/分布式集群。
- 未重新打包完整 64 位单盘镜像（64 位源码与内核未改动）；32 位内核已单独构建、
  正常启动与 KUnit 验证。