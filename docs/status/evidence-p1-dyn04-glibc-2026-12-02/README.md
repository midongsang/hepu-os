# DYN-04 动态 glibc double fault 修复证据（2026-12-02）

状态：**已修复并关闭**。`/bin/glibchello.elf` 在真实 QEMU 中稳定输出 `Hello, World!`，
`tools/gui_test.py --scenario dyn` 通过，64 位全量门禁未回退。

## 1. 修复前现象

从 pre-desktop 内核 shell 执行 `exec /bin/glibchello.elf`，glibc 在第一次 `uname` 之后
进入下一次系统调用时触发：

```text
[UNAME buf=...]
[EXCEPTION] vector=0x8 error=0x0 rip=0x1001D1
rsp=0xF000FF53F000FF53
```

`0x1001D1` 是 `syscall_entry_64` 中 `mov %gs:0x00,%rsp` 之后的 `push %rax`；
`rsp=0xF000FF53F000FF53` 说明 `%gs:0x00` 读到的是 GS_BASE=0 时的低内存 BIOS IVT 数据，
而不是本核内核栈。修复前原始串口见 `dyn-before-fix-double-fault.txt`。

## 2. 根因

`kernel/arch/x86_64/syscall64_full.c` 的 `sys_openat()` 调用了 **用户侧**
`user_lib.c:sys_open()`。该函数实现为 `syscall3(SYS_OPEN, ...)`，即在内核 ring0
上下文里再次执行 `syscall` 指令：

- 外层 syscall 入口已 `swapgs`，此时 `GS_BASE=percpu`、`KERNEL_GS_BASE=0`；
- 嵌套 `syscall` 再执行一次 `swapgs`，变成 `GS_BASE=0`、`KERNEL_GS_BASE=percpu`；
- 入口 `movq %rsp,%gs:0x08` 写到低内存，`movq %gs:0x00,%rsp` 从 BIOS IVT 取到
  非规范栈指针 `0xF000FF53F000FF53`；
- 随后的 `push %rax` 在坏栈上缺页，异常处理再次失败，升级为 `vector=0x8`
  double fault。

因此不是 glibc 版本或 `PT_INTERP` 映射问题，而是 **内核受理端误调用户侧 syscall
wrapper**。`uname` 只是把动态链接器推进到第一次 `openat("/lib/.../libc.so.6")` 的触发点。

## 3. 修复

`sys_openat()` 的两条返回路径从 `sys_open(...)` 改为内核受理端 `fs_do_open(...)`：

```c
return fs_do_open(full, flags, mode);
...
return fs_do_open(path, flags, mode);
```

`fs_do_open()` 已负责用户路径拷贝、VFS 存在性检查、`O_CREAT` 与 fd 分配，且不会在
ring0 内发起 syscall 指令。修复为单行语义替换，不改变 `openat` 对外 ABI。

同时修正 `tools/gui_test.py` 的 `scenario_dyn` 启动时序：启动时锁屏会吃掉第一枚按键，
原先 `f12` 被当作唤醒键，后续文本实际输入登录页。现在先 `space` 进登录页、`enter`
提交（无账户直接放行），再从串口确认 `unlock fade done` 后发送 `f12` 打开终端。
这是测试夹具修正，不放宽 `Hello, World!` 断言。

## 4. 验证

### 4.1 真实 QEMU 连续 3 次

入口：pre-desktop 内核 shell `exec /bin/glibchello.elf`，镜像 `/tmp/hepu64_dynfix1.img`。
每次均出现 `Hello, World!`，且 `[SYSCALL64] Process exited with code 0`：

- `dyn-hello-run1.txt`
- `dyn-hello-run2.txt`
- `dyn-hello-run3.txt`

### 4.2 GUI 场景

在最终门禁镜像 `/tmp/hepu64_gate.img` 上执行：

```bash
python3 tools/gui_test.py --image /tmp/hepu64_gate.img \
  --out /tmp/dyn04_gui_final --scenario dyn --boot-wait 22
```

返回码 0，输出 `[PASS] 动态链接 hello 输出 Hello, World!`；串口记录
`[WM] create Terminal 520x340`、`Hello, World!`、`Process exited with code 0`。
见 `gui-dyn.log`、`gui-dyn-serial.txt`、`07_dynhello.png`。

### 4.3 64 位全量门禁

`bash tools/gate64.sh` 单次全量：

```text
GATE64-SHELL smp=1: PASS
GATE64-SHELL smp=2: PASS
GATE64-DESKTOP smp=2: PASS
GATE64: PASS (serial shell UP/SMP2 + desktop SMP2)
```

见 `gate64-full.txt`；镜像 SHA-256 见 `image.sha256`。

## 5. 边界

- 本修复只覆盖 64 位 `sys_openat`；32 位路径未改，`tools/gate.sh` 不在本次验收范围。
- `sys_openat` 的相对路径分支仍按根目录解析（内核尚无进程级 cwd），本次未改变该语义。
- 其它 syscall 受理端是否存在同类“调用用户侧 wrapper”问题，已做一次符号抽查；
  本次只修已证实的 `sys_openat`，不据此宣称全仓清零。
