# v0.65.1 热修复证据（2026-12-09）

## 结论

`v0.65.0` 的 `SWAP-01` 已定位并修复：不是 swap 槽位逻辑，也不是换出锁竞争，而是 **IDE PIO 在未确认 `BSY=0 && DRQ=0` 时发下一条命令、且命令后没有 400ns 建立时间**，导致 1KB ext2 块的**首 512B 扇区**偶发写丢；`blk_cache` 又按“写成功”更新缓存，掩盖了盘上坏数据。

修复后对最终 `v0.65.1` 资产执行发布门禁：

- Legacy `hepu64_single.img`：连续 10 轮 `gate64` 全过（shell UP / shell SMP2 / desktop SMP2）。
- UEFI `hepu64_uefi.img`：3 次全零 OVMF 变量冷启动，3/3 进入 64 位图形桌面。
- `check_docs.py`：0 error。
- 32/64 全量 `tools/gate.sh`：`GATE: PASS`（32 位 kunit 连续 3 次 ALL PASS，64 位运行时全过）。
- 最终镜像串口显示 `HepuOS 64-bit Kernel v0.65.1`。

## 最终资产

```
accc57629f460cd807bd6a3b95417d94bd136297c7f4be9c4567ecc54b0d16fd  hepu64_single.img  (268435456 B)
49c4c5ed8234f4b54a7f176fee29fe6dbb0d6c15d94961f9701dde53599b198f  hepu64_uefi.img    (310395904 B)
```

## 根因证据

`swap_test` 坏页呈现稳定特征：`q511`（页尾）仍是本页 tag，`q0`（页首）为 0 或陈旧 PTE 样数据；即整页只有**第一个 512B 扇区**坏。

调试镜像 `SWAP_DEBUG=1` 记录写时 `wrote_q0=tag`，读回 `read_q0=0`；说明写调用返回成功但首扇区未真正落盘。`blk_cache` 写后立即更新缓存，所以“写后马上读”会命中正确缓存，掩盖盘上坏数据；只有缓存淘汰后从盘读才暴露。

## 修复提交

- `2f0474e` `fix(ide)`：新增 `ide_wait_idle()`（命令前要求 `BSY=0 && DRQ=0`）；单/多扇区读写在命令后补 400ns；ext2 1KB 块的 2 扇区写拆成两条单扇区命令。
- `c8f0a07` `fix(uart)`：COM1 RX FIFO/ring 加 irqsave 自旋锁，消除 IRQ4 与 shell 轮询同时读 RBR 造成的首字符重复（`hhello` / `ddate` / `eexit`）。
- `4ad8068` `test(regress)`：18 个用户态探针的 `out()` 改为整串一次 `write`，并新增 `tools/regress/swap_stress64.py`；消除多核日志插进 `RESULT` 中间造成的门禁假失败。
- `2cd4b29` `diag(swap)`：保留槽级 q0/q1/q64/q511 调试开关，默认不编入生产镜像。
- 版本提交：`version.h` bump 到 `0.65.1`。

## 复现与门禁命令

```bash
# 最终资产发布门禁（10 轮 Legacy + 3 轮 UEFI + docs）
HEPU_RELEASE_IMG=/tmp/v0.65.1/assets/hepu64_single.img \
HEPU_RELEASE_UEFI_IMG=/tmp/v0.65.1/assets/hepu64_uefi.img \
HEPU_RELEASE_GATE_RUNS=10 HEPU_RELEASE_UEFI_RUNS=3 \
HEPU_RELEASE_GATE_OUT=/tmp/v0.65.1/gate \
bash tools/release_gate.sh

# 32/64 全量门禁
bash tools/gate.sh
```

## 边界

- 本次只覆盖 QEMU Legacy + OVMF UEFI；裸机 UEFI 真机仍属于 M66 出口条件，未在本次热修复中验证。
- `SWAP-01` 的 `OPEN_BUGS` 状态改为“已修复（QEMU 门禁关闭）”，真机项保留在 M66 出口清单中，不能在 `0.68.0` 前删除。
