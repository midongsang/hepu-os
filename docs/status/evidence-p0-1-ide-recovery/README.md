# P0-1 / OPEN-M2-08-02：ATA PIO 错误锁存导致冷启动块读失败——修复报告

日期：2026-12-17　状态：✅ 已关闭

## 根因

x201/x203/x206 的串口证据显示：首次某个 ext2 块读返回 `ret=0xFFFFFFFFFFFFFFFF` 后，后续所有块读（`/bin/resident.elf`、桌面配置、字体等）全部连续失败，最终 `/bin/dash` 无法映射 `libc.so.6`。

代码路径在 `kernel/arch/x86_64/ide64.c`：

1. `ide_wait_idle()` 在发送新 ATA 命令**之前**检查状态寄存器，一旦看到上一条命令锁存的 `ERR/DF` 就立即返回 `-2`，根本不会写 Command 寄存器；
2. ATA 规定写 Command 寄存器会开始新命令并刷新错误位，但旧实现永远走不到这一步，因此一次瞬态错误会把后续所有块读永久卡死；
3. 端口 I/O 内联汇编缺少 `"memory"` clobber，编译器可跨端口访问重排内存操作，增加时序风险。

## 修复

- `ide_wait_idle()`：只等 `BSY=0 && DRQ=0`，不再被锁存的 `ERR/DF` 挡住新命令；命令级错误仍由 `ide_wait_drq()` / `ide_wait_data_complete()` 判定。
- 读/写失败时打印 `[IDE64] read fail lba=... step=... st=... err=...`，便于后续抓到真实首个错误。
- 新增 `ide64_soft_reset_locked()`（SRST 软复位 + 重新选盘）；公共读写入口失败后软复位并按读路径重试一次，避免瞬态超时继续放大。
- `inb/outb/inw/outw` 补 `"memory"` clobber。

## 确定性恢复验证

临时启动自检（验证后已摘除调用）：
- 对越界 LBA `0x7FFFFFFF` 发 READ：返回 `-1`，`st=0x41`（DRDY|ERR），`err=0x4`（ABRT）；
- 软复位后读 LBA 1：`rc=0`，`st=0x50`；
- 再次制造锁存 ERR（`st=0x41 err=0x4`），不复位直接走公共 `ide64_read_sector(1)`：`rc=0`；
- 自检 `pass=1`。

证据：`serial_ide_recovery_selftest.txt`。

## 20 次冷启动验收

- 镜像：`m2f1.img`（当前 `rootsrc` + 修复后内核）。
- 每次启动：执行 `/bin/dash /xrun.sh`，加载 libc、写 `/hepu_events.log`、exec `/usr/lib/xorg/Xorg`。
- 结果：**20/20 PASS**，无 `read fail` / `reset retry` / `failed to map` / `ret=0x`；摘要见 `coldboot_20_summary.txt`，代表日志 `serial_coldboot_01.txt`。

## 边界

原始的“第一次瞬态命令错误”在修复后 20 次冷启动中未再出现；本次修复消除的是它被错误锁存放大成永久 I/O 卡死的机制，并加入复位重试。若后续再次出现首个错误，串口会留下 `[IDE64] read fail ... st=/err=` 与 `[IDE64] read-* reset retry ...` 供继续定位。5 分钟级长跑与写盘压测归入后续 P0 回归。
