---
title: 2026-12-05 归档分支独有提交整合评审
status: active
updated: 2026-12-05
---

# 2026-12-05 归档分支独有提交整合评审

基点 `main a9ee12c`，评审分支 `integrate/reviewed-2026-12-05`。本文只记录
“归档后仍有独有提交”的四条线索：TLS e2e、G32、ext2 P4B WIP、service WIP。

## 1. 结论

| 来源提交 | 处理 | 结果 |
|---|---|---|
| `938fdf6` TLS e2e WIP | 已并入 | `0214b42 test(tls)`；正向、bad-san、negative 三模式通过 |
| 无（集成期修复） | 已并入 | `1cd9bd3 fix(boot)`：stage2 64 位加载区 40→42 块 |
| `beeb571` G32 持屏 | 已并入 | `01002cf feat(g32)`；32 位冒烟 PASS，UEFI 32 位 `[GFX32]` 命中 |
| `6a21694` ext2 P4B WIP | **未并入** | 其基线 `65bfb91` 早于 main 的 P4B `2dabb52` / P4C `730aa9f`；主线实现更完整 |
| `43bf38e` service WIP | **未并入** | 监督器功能 `9a48877` / `9168251` / `b3274bc` 已在 main；该提交是未定位卡死的回退试验 |

## 2. TLS e2e 与 stage2 加载区

取入 `tools/tls_e2e/` 的证书生成、s_server、串口 relay、QEMU 驱动与断言脚本。
与旧分支的差异：

- 测试信任锚只写 `kernel/include/tls12_trusted_ca_test.h`，不触碰生产空锚
  `kernel/include/tls12_trusted_ca.h`；
- 构建失败也清理测试头，以及带 `HEPU_TLS_E2E_SELFTEST` 宏的
  `tls12_client.o` / `tls12_e2e_selftest.o` / `kernel_main_64.o`，避免默认构建复用
  带测试锚/自检调用的对象；
- QEMU 内存从 256MB 对齐到主分支 TLS 测试的 1GB。

**集成期根因**：TLS 自检构建的 64 位内核为 `1,312,664` 字节，超过 stage2 原
40 块 × 32KB = `1,310,720` 字节的加载上限，镜像被截断后启动即崩。stage2 扩到
42 块（`1,376,256` 字节），硬盘上界 LBA4688，仍给 32 位内核 LBA4700 留 12 扇区；
默认内核 `1,306,008` 字节不受影响。

## 3. G32

`beeb571` 的 4 个文件应用时只有 `kernel/arch/x86/kernel.c` 冲突，原因是 main 已把
启动标题版本改为 `HEPU_OS_VERSION`；保留 main 的版本宏，不回到旧的 `v0.10.0` 字面量。

验证：

- 32 位纯内核冒烟：`serial=1 initrd=1 net=1 desk=1 fault=0 bound=1` → PASS；
- UEFI 镜像选 32 位：串口出现 `[BOOT] Mode: 32-bit i386` 与
  `[GFX32] bootloader holds the boot screen, kernel text goes to serial only`；
- 加载屏帧 `loading.png` 全屏非黑 2,073,600 像素；接管后 0.2s / 0.5s / 1.0s 与桌面
  帧见 `evidence-integration-2026-12-05/g32/`。

## 4. 为什么 ext2 与 service 没合

**ext2 `6a21694`**：提交基于 `65bfb91`，是 P4B 的另一版实现；main 随后已有
`2dabb52`（P4B 只读）与 `730aa9f`（P4C 写路径）。cherry-pick 后只剩三处冲突，其中
`ext2_alloc.c` 的整块覆盖判断主线版本更直接，`ext2_algo.c` 只差两个诊断计数器，
`ext2.c` 的 `ext2_sb` 全局别名没有功能收益。合入会覆盖主线已验证的 P4B/P4C，
故保留归档，不降级主线。

**service `43bf38e`**：监督器主体（依赖拓扑、健康列、退避状态机、shell 展示）已在
main 的 `9a48877` / `9168251` / `b3274bc`。`43bf38e` 自身是“把音频后端从服务 start
挪回桌面阶段”的试验补丁，其证据文档明确记录 A/B 两种改法都仍停在 IRQ 使能之后，
根因未定位。把未闭合的 WIP 合进主线没有收益，保留在归档分支与 WIP 标签。

## 5. 验证

`tools/gate.sh` 在整合分支干净跑完 8 项：

```
[1/8] 32 位构建 0 error
[2/8] 64 位构建 0 error
[3/8] VFS 跨启动 PASS
[4/8] p3-security 带盘 2/2/0
[5/8] kunit 连续 3 次 ALL PASS
[6/8] 64 位运行时 shell UP/SMP2 + desktop SMP2 PASS
[7/8] 布局审计 612 单元格 PASS
[8/8] GATE: PASS
```

完整输出见 `evidence-integration-2026-12-05/gate.log`；TLS 三模式日志见同目录
`tls/`，G32 帧与串口见 `g32/`。

## 6. 复现

```bash
cd /home/user/Doubao/chats/38452875115179010/wt-integrate-2026-12-05
bash tools/tls_e2e/run_tls_e2e.sh positive
bash tools/tls_e2e/run_tls_e2e.sh bad-san
bash tools/tls_e2e/run_tls_e2e.sh negative
bash tools/gate.sh
```

G32 的 UEFI 32 位帧采集沿用
`/home/user/Doubao/chats/38452875115179010/evidence-holdscreen-g32-2026-11-17/scripts/boot_capture.py`，
菜单需发 `sendkey 2` 选 32 位；本次采集脚本把原来的 down+ret 改成数字键 2。
