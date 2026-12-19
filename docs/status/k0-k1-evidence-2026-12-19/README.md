# K0/K1 用户态桌面协议与计算器迁移证据（2026-12-19）

对应设计：`docs/design/K0_USER_DESKTOP_PROTOCOL.md`
对应状态：`docs/status/K0_K1_USER_DESKTOP_2026-12-19.md`

## 测试镜像与运行条件

- 内核：`DESK_DEFAULT=udesk` 的 64 位测试构建（默认发布仍为 hpdesk）；
- 用户程序：`desk_compositor.elf`、`calculator_gui.elf`、`hello-gui.elf`、`libhepuui.a`；
- rootfs 注入：`/bin/udesk64.elf`=compositor，`/desk_app` 分别指向
  `/bin/calculator_gui.elf` 或 `/bin/hello-gui.elf`；
- QEMU：`-m 1024 -smp 2 -vga std -display none -nic none -device qemu-xhci
  -device usb-kbd -device usb-tablet`，1024×768，串口 `serial.log`；
- 输入事件通过 QMP `input-send-event` 注入鼠标绝对坐标/按键（usb-tablet / usb-kbd）。

## 串口取证

| 文件 | 关键行 |
|---|---|
| `serial-calculator.log` | `[COMPOSITOR] start pid=100`；`spawn launcher_pid=4 target=/bin/calculator_gui.elf`；`[FORKTRAMP] cpu=0x1 ...`；`[CALC-GUI] start pid=102`；`[SHM64] attach id=0x1 pid=0x64 pages=0x8D`；`[SHM64] attach id=0x1 pid=0x66 pages=0x8D`；`[COMPOSITOR] CONNECT app_pid=102 win=1 shm=1 size=360x400`；`[HEPUUI] CONNECTED pid=102 win=1 shm=1 surface=360x400`；`[CALC-GUI] READY ...`；`[COMPOSITOR] COMMIT first frame app_pid=102 win=1`；`EXPR 7 + 8 = 15`；`EXPR 9 * 9 = 81`；`ERROR divide by zero`；`[COMPOSITOR] title close clicked`；`[CALC-GUI] EXIT ticks=872`；`[COMPOSITOR] CLOSE app_pid=102 frames=14`；`[COMPOSITOR] exit ticks=1506 frames=14`；`[SHM64] release id=0x1 pid=0x64` |
| `serial-hello.log` | `[HELLO-GUI] start pid=102`；`[COMPOSITOR] CONNECT app_pid=102 win=1 shm=1 size=420x280`；`[HELLO-GUI] READY pid=102 win=1 shm=1`；`CLICK count=1/2/3 pid=102`；`[COMPOSITOR] ESC received`；`[HELLO-GUI] exit key=27`；`[HELLO-GUI] EXIT clicks=3 ticks=319`；`[SHM64] release id=0x1 pid=0x64` |

## 截图取证（raw/ 与 docs/assets/）

| 文件 | 场景 |
|---|---|
| `raw/calculator-initial.ppm/.png` | compositor 首帧 + 等待应用窗口（`WAITING FOR APP CONNECT...`） |
| `raw/calculator-7plus8.ppm/.png` | 鼠标依次点 `7 + 8 =`，共享表面显示 `15`，标题栏/关闭按钮/指针可见；对应 `docs/assets/k0-user-compositor-calculator-2026-12-19.png` |
| `raw/calculator-9x9.ppm/.png` | 鼠标点 `C` 后用键盘 `9 * 9 Enter`，显示 `81` |
| `raw/calculator-divzero.ppm/.png` | 键盘 `5 / 0 Enter`，显示红色 `ERROR`；对应 `docs/assets/k0-user-compositor-calculator-error-2026-12-19.png` |
| `raw/hello-initial.ppm/.png` | `hello-gui` 首次连接后的初始界面 |
| `raw/hello-clicks3.ppm/.png` | 鼠标点击 `CLICK ME` 三次后显示 `CLICKS: 3`；对应 `docs/assets/k0-user-compositor-hello-gui-2026-12-19.png` |

## 复跑步骤（摘要）

```bash
cd hepu-os
make -C kernel/arch/x86_64 -j4 DESK_DEFAULT=udesk
make -C user -j4
HEPU_IMG=/tmp/k1.img HEPU_BUILD_DIR=/tmp/k1build bash tools/make_single_img64.sh

# 从 k1.img 抽出 ext2 根分区（LBA13000 起 224MiB）
dd if=/tmp/k1.img of=/tmp/k1_rootfs.ext2 bs=512 skip=13000 count=458752 status=none
# debugfs -w 写入：
#   rm /bin/udesk64.elf ; write user/build/desk_compositor.elf /bin/udesk64.elf
#   rm /bin/calculator_gui.elf ; write user/build/calculator_gui.elf /bin/calculator_gui.elf
#   rm /bin/hello-gui.elf ; write user/build/hello-gui.elf /bin/hello-gui.elf
#   write /tmp/desk_app.txt /desk_app   # 内容 /bin/calculator_gui.elf 或 /bin/hello-gui.elf
dd if=/tmp/k1_rootfs.ext2 of=/tmp/k1.img bs=512 seek=13000 conv=notrunc status=none
# 内核已由 make_single_img64.sh 写入 LBA1800；若替换内核：
# dd if=build_x86_64/hepu-kernel64.bin of=/tmp/k1.img bs=512 seek=1800 conv=notrunc status=none

# QEMU 启动（工具链路径按本机）
QEMU64=../.toolchain/pkg/root2/usr/bin/qemu-system-x86_64
export QEMU_DATADIR=../.toolchain/pkg/datadir
export QEMU_MODULE_DIR=../.toolchain/pkg/root2/usr/lib/x86_64-linux-gnu/qemu
export LD_LIBRARY_PATH=../.toolchain/pkg/root2/lib/x86_64-linux-gnu:../.toolchain/pkg/root2/usr/lib/x86_64-linux-gnu
$QEMU64 -L $QEMU_DATADIR -boot c \
  -drive format=raw,file=/tmp/k1.img,file.locking=off,snapshot=on \
  -m 1024 -smp 2 -rtc base=localtime -vga std -display none -nic none \
  -device qemu-xhci -device usb-kbd -device usb-tablet \
  -serial file:/tmp/k1run/serial.log \
  -monitor unix:/tmp/k1run/monitor.sock,server,nowait \
  -qmp unix:/tmp/k1run/qmp.sock,server,nowait
```

`DESK_DEFAULT` 只改 `desk_runtime.c` 在 `bootopts_desk()` 为空时的默认后端；
发布构建不传该变量，仍为 `hpdesk`。BIOS 引导器的 LBA11 配置区（write_config.py）
目前未在 `hepboot.S/stage2_64.S` 中消费，因此测试镜像使用编译期默认而不是
`hepu.desk=udesk` 启动参数。