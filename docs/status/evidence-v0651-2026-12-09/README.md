# v0.65.1 热修复证据（2026-12-09）

## 结论

`v0.65.0` 的 `SWAP-01` 已定位并修复。坏页有两种现场：`q0=0`/`q511=tag`（首扇区丢失）和 `q0=tag`/`q511=0`（页尾丢失）。已确认的叠加因素是：**IDE PIO 在未确认 `BSY=0 && DRQ=0` 时发下一条命令、且命令后没有 400ns 建立时间**，导致 1KB ext2 块首扇区偶发写丢；1KB 块读仍走多扇区 PIO，最后一扇区可能未搬完；SMP2 下 `blk_cache` 全局槽/LRU 无锁，换出线程与 resident I/O 可能选中同一 victim 互相覆盖；`blk_cache` 又按“写成功”更新缓存，掩盖盘上坏数据。最终修复见 `b4d6df7`。

修复后对最终 `v0.65.1` 资产执行发布门禁：

- Legacy `hepu64_single.img`：连续 10 轮 `gate64` 全过（shell UP / shell SMP2 / desktop SMP2）。
- UEFI `hepu64_uefi.img`：3 次全零 OVMF 变量冷启动，3/3 进入 64 位图形桌面。
- `check_docs.py`：0 error。
- 32/64 全量 `tools/gate.sh`：`GATE: PASS`（32 位 kunit 连续 3 次 ALL PASS，64 位运行时全过）。
- 最终镜像串口显示 `HepuOS 64-bit Kernel v0.65.1`。

## 最终资产

发布资产：`/tmp/v0.65.1-final2`（commit `9594e2a`，`dirty=false`），已上传到
<https://github.com/midongsang/hepu-os/releases/tag/v0.65.1>（Release id `474882965`）。

- `hepu64_single.img` 268435456 B，`sha256:2247e87734e778136c7db1c1085060d1eba1fcf7052016ab46de191630b0ad52`
- `hepu64_uefi.img` 310395904 B，`sha256:b68d04381a58a6eeb1fe81f4071734962a923fdcb407deb4fc94714230877cb8`

上传后 API 回读 `digest` 与上述 SHA 一致；重新下载两资产后对下载字节复跑
Legacy 10/10、UEFI 3/3 和 docs，全部 PASS。

最终字节以 `release_build.sh` 产出的 `manifest.json` / `SHA256SUMS` 为准；发布页资产的
`digest` 必须与 manifest 一致。不得把 `/tmp` 里的旧候选镜像当作发布资产。

## 根因证据

`swap_test` 坏页呈现两种稳定特征：`q0=tag`、`q511=0`，即整页只剩**页尾**丢失；以及 `q0=0`/陈旧 PTE 样数据、`q511=tag`，即整页只剩**第一个 512B 扇区**坏。两者都指向 IDE PIO 的扇区搬运边界和块缓存并发，而不是 swap 槽位逻辑。

调试镜像 `SWAP_DEBUG=1` 记录写时 `wrote_q0=tag`，读回 `read_q0=0`；说明写调用返回成功但首扇区未真正落盘。`blk_cache` 写后立即更新缓存，所以“写后马上读”会命中正确缓存，掩盖盘上坏数据；只有缓存淘汰后从盘读才暴露。

## 修复提交

- `2f0474e` `fix(ide)`：新增 `ide_wait_idle()`（命令前要求 `BSY=0 && DRQ=0`）；单/多扇区读写在命令后补 400ns；ext2 1KB 块的 2 扇区写拆成两条单扇区命令。
- `b4d6df7` `fix(smp2)`：`blk_cache` 读/写/失效/flush/stats 全部加 `g_cache_lock`；键盘 IRQ 只处理 `OUTPUT_FULL && !AUX` 的字节；IDE 1KB 块读也拆成单扇区命令（与写路径对称）。
- `c8f0a07` `fix(uart)`：COM1 RX FIFO/ring 加 irqsave 自旋锁，消除 IRQ4 与 shell 轮询同时读 RBR 造成的首字符重复（`hhello` / `ddate` / `eexit`）。
- `4ad8068` `test(regress)`：18 个用户态探针的 `out()` 改为整串一次 `write`，并新增 `tools/regress/swap_stress64.py`；消除多核日志插进 `RESULT` 中间造成的门禁假失败。
- `abcde19` `fix(kbd)`：PS/2 键盘 IRQ1 与 syscall 轮询在 SMP2 下会同时读 `0x60` 并重复解码同一 scancode；给中断/轮询/缓冲加 irqsave 锁，消除用户 shell 的 `daate` 重复字符与 `date` 门禁失败。
- `2cd4b29` `diag(swap)`：保留槽级 q0/q1/q64/q511 调试开关，默认不编入生产镜像。
- 版本提交：`version.h` bump 到 `0.65.1`。

## 上传字节一致性教训

`gh release upload`（本机 gh 2.4.0）对大镜像出现过“HTTP 404 退出但资产已创建、且
`digest` 与本地不一致”的行为；同一版 `v0.65.0` 也出现过一次。改用 GitHub
`uploads.github.com` API 直传后，**并行上传两个大资产**又出现过 422/401 响应但资产
已创建、`digest` 与本地不一致；删除后改为**串行**上传，API `digest` 才与本地 SHA 一致。
因此发布脚本必须串行上传，并在每次上传后回读 `digest`、重新下载 SHA256、再跑发布门禁；
不得只信 HTTP 状态码或 `gh release upload` 的退出码。

## 复现与门禁命令

```bash
# 最终资产发布门禁（10 轮 Legacy + 3 轮 UEFI + docs）
HEPU_RELEASE_IMG=<dist>/hepu64_single.img \
HEPU_RELEASE_UEFI_IMG=<dist>/hepu64_uefi.img \
HEPU_RELEASE_GATE_RUNS=10 HEPU_RELEASE_UEFI_RUNS=3 \
HEPU_RELEASE_GATE_OUT=<dist>/gate \
bash tools/release_gate.sh

# 32/64 全量门禁
bash tools/gate.sh

# 一次构建、一次验收、一次上传（推荐）
HEPU_DIST_DIR=<dist> JOBS=2 bash tools/release_build.sh
```

## 边界

- 本次只覆盖 QEMU Legacy + OVMF UEFI；裸机 UEFI 真机仍属于 M66 出口条件，未在本次热修复中验证。
- `SWAP-01` 的 `OPEN_BUGS` 状态改为“已修复（QEMU 门禁关闭）”，真机项保留在 M66 出口清单中，不能在 `0.68.0` 前删除。
