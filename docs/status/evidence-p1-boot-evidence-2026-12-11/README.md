# P1 启动取证环与降级屏（2026-12-11）

镜像：`/tmp/hepu64_single.img`（256 MiB，legacy 双内核；32 位内核在 LBA4700，64 位在 LBA1800）
环境：QEMU 6.2.0 / TCG（无 KVM）/ SeaBIOS / `-vga std`

## 结论

- 32 位图形初始化失败时，能把最后 20 条启动事件打到 80×25 文本屏，并停在 `PANIC-BOOT-TEXT`，不会继续跑桌面把证据覆盖掉。
- 64 位正常启动会把 5 条关键事件追加到 `/data/boot.log`：`BOOT64 → DESKTOP-BEGIN → GFX-REQ → GFX-INIT → DESKTOP-OK`。
- 32 位早期（文件系统还没挂载）没有 `/data` 可写，完整串口日志是 COM1；屏底明确写 `log: COM1 (early boot)`，不谎称已经落盘。
- 失败路径的串口行、VGA 文本缓冲区、QEMU 真实 `screendump` 三者一致；`raw/screen-badvbe.txt` 可直接逐行核对。

## 产物

| 文件 | 内容 |
| --- | --- |
| `docs/assets/boot-evidence-text-0.69.1.png` | 32 位图形失败降级屏，720×400，QEMU `screendump` 原图 |
| `raw/text-mode-badvbe.png` | 同上，证据目录内副本 |
| `raw/vga-text-badvbe.bin` | 同一实例 `0xB8000` 的 4000 字节文本缓冲区 |
| `raw/screen-badvbe.txt` | 上述缓冲区按 80×25 / 8×16 解码出的文字 |
| `raw/serial-32-badvbe.log` | 32 位降级实例串口日志 |
| `raw/boot.log` | 64 位正常启动后 `/data/boot.log` 原文 |
| `raw/serial-64-normal.log` | 64 位正常启动串口日志 |

降级屏文字（与 `raw/screen-badvbe.txt` 一致）：

```text
HEPU BOOT EVIDENCE (last 20)
graphics init failed
1 BOOT32       rc=0 i386 entry
2 VBE-0x6000   rc=-2 mode missing
3 VBE-SET      rc=-22 req=1920x1080x32 bad mode 0xFFFF
invalid VBE mode 0xFFFF (fault injection)
PANIC-BOOT-TEXT  log: COM1 (early boot)
```

64 位 `/data/boot.log` 原文：

```text
1 BOOT64       rc=0 x86_64 entry
2 DESKTOP-BEGI rc=0 req=1920x1080x32 calling desktop64_init
3 GFX-REQ      rc=0 req=1920x1080x32 edid=1024x768 UEFI GOP/dispi preferred
4 GFX-INIT     rc=0 req=1920x1080x32 edid=1024x768 GOP framebuffer ready
5 DESKTOP-OK   rc=0 req=1920x1080x32 GUI main loop ready
```

## 复现

### 1. 64 位正常启动落盘

```bash
make -j4
bash tools/make_single_img64.sh          # 输出 /tmp/hepu64_single.img

qemu-system-x86_64 -m 1024 -smp 2 -machine pc -accel tcg \
  -vga std -display none \
  -serial file:serial-64-normal.log \
  -monitor unix:mon.sock,server,nowait \
  -drive file=/tmp/hepu64_single.img,format=raw,media=disk,index=0,file.locking=off \
  -boot c

# 进桌面后从镜像里读 /data/boot.log（不需要 root 挂载）
dd if=/tmp/hepu64_single.img of=/tmp/part.img bs=512 skip=13000 status=none
debugfs -R "dump /data/boot.log /tmp/boot.log" /tmp/part.img
```

本次实测串口末尾：

```text
[DESKTOP64] Desktop initialized: 1920x1080
[INIT] Desktop environment ready
[Hepu Desktop] booting to lock screen
```

`/data/boot.log` 为上面的 5 行，299 字节；`boot_ev_flush_disk()` 在
`desktop64_init() == 0` 后调用，桌面启动失败则不会写“成功”。

### 2. 32 位图形失败降级屏

构建诊断内核（`HEPU_BOOTTEST_BAD_VBE` 只在 `BAD_VBE=1` 时编入，正常构建不含）：

```bash
make BAD_VBE=1 BUILD_DIR=build_badvbe -j4
```

为了在 QEMU 里拍到**字库完整**的文本屏，测试 stage2 用 `BAD_VBE=1` 模拟“固件不提供 VBE”，
保持 BIOS 文本模式与字库；再把诊断内核放进 LBA4700，配置扇区写成 32 位启动：

```bash
make -C tools/hepboot/x86_64 bad-vbe
cp /tmp/hepu64_single.img /tmp/hepu-text.img
dd if=tools/hepboot/x86_64/stage2_64_badvbe.bin of=/tmp/hepu-text.img bs=512 seek=34 count=64 conv=notrunc
dd if=build_badvbe/hepu-kernel.bin of=/tmp/hepu-text.img bs=512 seek=4700 conv=notrunc
printf 'HPCF\x02\x00\x00\x00' | dd of=/tmp/hepu-text.img bs=1 seek=$((33*512)) conv=notrunc

qemu-system-x86_64 -m 1024 -smp 2 -machine pc -accel tcg \
  -vga std -display none \
  -serial file:serial-32-badvbe.log \
  -monitor unix:mon.sock,server,nowait \
  -drive file=/tmp/hepu-text.img,format=raw,media=disk,index=0,file.locking=off \
  -boot c
```

QEMU monitor 里取真实屏幕和文本缓冲区：

```text
screendump text-mode-badvbe.ppm
memsave 0xb8000 4000 vga-text-badvbe.bin
quit
```

串口关键行：

```text
[Stage2_64] VBE mode set FAILED, using text mode
[DEGRADE] force TEXT
[DEGRADE] reason: invalid VBE mode 0xFFFF (fault injection)
[DEGRADE] VGA text mode set
```

## 代码位置

- `kernel/arch/x86/boot_guard.c`：`boot_ev_stage()` 内存环、`boot_ev_format_last()`、`boot_ev_flush_disk()`；
  事件同时写 COM1 短行，失败时文本屏统一打印。
- `kernel/arch/x86/boot_degrade.c`：`boot_degrade_force_text()` 先关 VBE、复位序列器、恢复
  80×25 寄存器和 8×16 字库，再打印最后 20 条；末尾停住，避免后续日志覆盖。
- `kernel/arch/x86/vga_gfx.c`：切回文本模式时保存/恢复 IF；先关 Bochs/QEMU VBE，再写 VGA 寄存器，
  否则 VBE 仍接管输出。
- `kernel/arch/x86/kernel.c`：32 位 `boot_ev_platform_flush()` 写 `/data/boot.log`（64 KiB 轮转一代）；
  `HEPU_BOOTTEST_BAD_VBE` 分支只用于证据构建。
- `kernel/kernel_main_64.c`：64 位 `boot_ev_platform_flush()` 与 5 个启动事件；`desktop64_init()`
  失败时记录 `DESKTOP-FALLBACK` 并落盘。
- `kernel/arch/x86_64/desktop64.c`：`gfx64_init` 失败/无 GOP 模式时打印 `[GFX-FALLBACK]` 和证据，
  返回文本 shell，不把“图形没起来”伪装成桌面成功。

## 口径与限制

1. **这是故障注入证据，不是自然坏机统计。** `bad mode 0xFFFF` 由 `HEPU_BOOTTEST_BAD_VBE` 编入；
   正常发布镜像不含该分支。它证明“失败时屏幕/串口/落盘三路都有可核对内容”，不等于现场故障率。
2. **为什么测试 stage2 要模拟“无 VBE”。** 默认 QEMU `-vga std` 先设 VBE、再强制切回文本时，
   QEMU 的 VBE 路径会把 VGA 字库平面留空；`screendump` 只能拍到纯蓝底，虽然 `0xB8000`
   缓冲区里文字完整。为了给出一张**真实可读的屏幕照片**，测试 stage2 走“固件没有 VBE”的
   分支，BIOS 字库没有被破坏；内核仍执行同一套 `boot_degrade_force_text()`。
   真实老机器没有 VBE 时走的就是这条路径；有 VBE 但图形初始化失败时，真实 BIOS 通常会保留
   字库，QEMU stdvga 的纯蓝屏是模拟器限制，不能当成系统行为。
3. **32 位早期不写 `/data/boot.log`。** 降级发生在 ext2 挂载之前，屏底写 `COM1 (early boot)`；
   32 位正常走到 shell 后才会调用 `boot_ev_flush_disk()` 写 `/data/boot.log`。
4. **64 位 UEFI 失败时没有 VGA 文本屏。** UEFI GOP 下 0xB8000 不可见；64 位失败路径把证据写串口
   （`[GFX-FALLBACK]`）并回文本 shell。文本屏证据来自 legacy/32 位路径。
5. **自动检测边界。** 32 位目前由诊断构建注入触发；生产环境的“图形初始化失败”还没有一个
   跨固件可靠的探测点（无 VBE 仍可走 0x13，无 VGA 连文本都没有）。64 位已有
   `desktop64_init()` 失败兜底和 `/data/boot.log`。这一条留 P2，不把注入证据说成自动检测。

## 门禁

```bash
python3 tools/check_docs.py
```

本次结果见 `raw/check_docs.txt`；`warns=0 errors=0`。
