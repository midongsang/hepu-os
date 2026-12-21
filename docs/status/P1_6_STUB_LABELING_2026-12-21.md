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

## 限制

- 三个模块仍保留占位 API 函数与内存结构（供现有 32 位菜单/界面枚举），本轮只做诚实标注
  与阻断 `ai_load_model` / `dist_cluster_join` 的假成功，不实现真实 AI/企业 MDM/分布式集群。
- 未重新打包完整 64 位单盘镜像（64 位源码与内核未改动）；32 位内核已单独构建、
  正常启动与 KUnit 验证。