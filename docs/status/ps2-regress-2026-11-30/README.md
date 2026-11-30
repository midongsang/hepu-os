# 纯 PS/2 32 位回归（2026-11-30）

## 背景

`tools/regress/lib_qemu.sh` 的 `q_start()` 原本硬编码
`-device qemu-xhci -device usb-kbd -device usb-mouse`，"32 位键鼠回归"实际一直走
USB HID，纯 PS/2（i8042 IRQ1 键盘 / IRQ12 鼠标）路径没有回归覆盖。

## 设备口径（可核验）

- `q_start "$SER" ps2`：命令行**不出现** `qemu-xhci` / `usb-kbd` / `usb-mouse`，
  只保留 QEMU 默认 i8042 PS/2 键盘 + 鼠标；其余参数（OVMF、`-m 1024`、`-smp 2`、
  `-vga std`、e1000 nic、`snapshot=on` 只读共享镜像）与默认模式一致。
- `q_start "$SER"`（不传第二参，或 `HEPU_INPUT=usb`）保持历史 USB 设备集不变，
  其余回归脚本语义不受影响。

## 复现命令（worktree 内，2 核串行构建）

```bash
cd <worktree>
HEPU_EV=/home/user/Doubao/chats/38452875115179010/evidence-ps2-regress-2026-11-30 \
HEPU_VNC=5903 HEPU_MAKE_JOB=1 bash tools/regress/build_all.sh
HEPU_EV=/home/user/Doubao/chats/38452875115179010/evidence-ps2-regress-2026-11-30 \
HEPU_VNC=5903 bash tools/regress/boot32_ps2.sh
```

- 实例目录 `.toolchain/run/inst/ps2-regress32`；VNC 5903（5902 归另一实例）。
- QEMU 启动经 `flock /tmp/hepu-qemu.lock` 串行；退出只 kill 自己 pidfile 的 pid，
  不做全局 pkill。

## 链路与实测结果（QEMU 合成环境，非真机）

| 步骤 | 判据 | 结果 |
| --- | --- | --- |
| 菜单 PS/2 键盘选 32 位 | 串口 `Mode: 32-bit i386` | 通过 |
| 桌面起帧 | 串口 `elastic free desktop init done` | 通过 |
| PS/2 键鼠初始化 | 串口 `[KEYBD32] PS/2 keyboard init done (IRQ1, 8042)`、`[MOUSE32] init done x=160 y=100` | 通过 |
| PS/2 鼠标分段相对位移点击 Settings「系统」导航 | 串口 `[SETTINGS32] nav page=0x2` + 截图导航高亮/System 页 | 通过 |
| F12 打开终端输入行 | 截图终端窗口 | 通过 |
| Ctrl+Space 切换 IME | 串口 `[IME] mode=en` → `[IME] mode=zh` | 通过（本次修复后） |
| 键入 `nihao` 候选上屏 | 截图候选条 `ni hao / 1.你好 2.你好` | 通过 |
| 数字 1 选词提交 | 串口 `[IME] commit: 你好`（UTF-8 字节 `e4 bda0 e5 a5 bd`）+ 截图输入行 `你好` | 通过 |

## 本次内核侧改动（最小、诊断/修复性质）

1. `kernel/arch/x86/keyboard.c`：Ctrl+Space 在扫描码转换时刻固化为组合键码
   `0x96`。原实现里释放码在软irq排空阶段已清掉 `ctrl_pressed`，终端稍后取字符时
   再查 `keyboard_ctrl_down()` 为 0，组合键退化成普通空格；另补一条 PS/2 键盘
   初始化串口直写（图形模式下 `vga_puts` 不镜像到 COM1）。
2. `kernel/arch/x86/s1_terminal32.c`：`0x96` 映射到 IME 切换（与 F9 `0x95` 同路径）。
3. `kernel/arch/x86_64/hpdesk.c`：Settings 导航/语言切换标记镜像到串口。
4. `kernel/arch/x86_64/hs_ime.c`：IME 模式切换与候选提交补串口标记。

## 限制与待办

- 结论仅基于 QEMU 6.2 合成环境；未在真机 PS/2 硬件上验证。
- 候选条存在与否以截图目视判读为准；串口没有候选渲染日志。
- 32 位终端回显 `你好` 后按回车走的是未知命令分支，属既有终端行为，与本次回归无关。
