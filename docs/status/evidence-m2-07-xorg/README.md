# M2-07 真 Xorg on fbdev — X11 客户端窗口链路已通（2026-12-16）

## 已打通（实测）
- Xorg 21.1.7 (bookworm i386) 在 `/dev/fb0` 上完成 fbdev 探测：
  `using /dev/fb0`、`hepu-fb0 (video memory 3072kB)`、`Virtual size 1024x768`、shadow framebuffer 启用。
- 为到达这一步补的 i386 系统调用：socketcall(102) 全子调用、getrlimit/ugetrlimit(NOFILE=1024)、
  getppid、_llseek(140)、getdents(209/220 流式游标)、fcntl64(221)、epoll 老号(254-256)、
  mremap(163)、readlink(85 + /sys/class/graphics/fb0 特判)、clock_getres(266/406)、umask、
  fork(2)、vfork(190)、clone(120, 仅 stack==0 走 fork)、wait4(114)。
- 新增 `/dev/ttyS0`、`/dev/console` 字符设备（写直送串口），`-logfile /dev/ttyS0` 才能取到 Xorg 日志。
- fb 写侧 ioctl：FBIOPUTCMAP/FBIOPUT_VSCREENINFO/FBIO_WAITFORVSYNC/FBIOPAN_DISPLAY 返 0，FBIOBLANK 保持 ENOSYS。
- `flag_var_screeninfo` 布局修正（red/green/blue 三组 offset/length/msb）。
- `fbdevhw.so` 副本（Xorg 子模块只试 `%s.so`）。

## 当前卡点（唯一）
Xorg 调 `xkbcomp` 失败 → `Failed to activate virtual core keyboard: 2` → 服务器退出（`cmd returned 100`）。

根因链已定位到最后一跳：
1. glibc 2.35 i386 的 `fork()` 走 **clone(120)**，不是 fork(2)（forkprobe 实测：补 120 前 `unhandled 0x78`）。
2. 补 clone(120)→fork 后，fork 成功（`[SYSCALL] fork() created child pid: 4`），
   但**子进程第一条指令就 page fault**：`terminated by exception, vector=0xE`
   （见 `serial_fork_child_fault.txt`），随后父进程 `wait4` 拿不到子进程。
3. 结论：内核 fork 的用户地址空间克隆不完整（页表/栈/COW 未复制），xkbcomp 根本起不来。

## 下一步（按顺序）
1. 修 fork 子进程地址空间：复制用户页表 + 栈/堆映射，或实现 COW；验证 `forkprobe.elf` 输出
   `child pid=... / parent got 4 status=1792 / FORKPROBE DONE`。
2. 补 `execve(11)`、`pipe(42)`、`pipe2(344)`：xkbcomp 需要 管道 + exec。
3. 再跑 Xorg，目标：XKB 通过、`cmd returned 0`、出现根窗口。
4. 起 `xeyes`/`xclock` 截图 + evdev 键鼠交互（M2-07 验收）。
5. 清理调试打印（`[T] nr=`、`[OA]`、`socketcall call=`）。

## 复现
```
cd ~/hepu-cache
./mkimg.sh "/usr/lib/xorg/Xorg :0 -config /etc/X11/xorg.conf -logfile /dev/ttyS0 -verbose 6 -extension GLX -noreset -novtswitch -nolisten tcp"
./runx.sh ~/hepu-cache/logs/xNN.log 60 115
```

## 2026-12-15 第二轮：fork 已能创建子进程，仍差最后一步

本轮把 fork 从「unhandled clone(120)」推进到「子进程能起跑」：

| 修复 | 证据 |
|---|---|
| i386 `clone(120)`（stack==0 → fork）、`wait4(114)` | `serial_fork_child_fault.txt` 前身 |
| int80 入口填本核返回上下文（`syscall64_set_pcpu_user_ctx`）——此前 fork 快照取到的是上一条 64 位 syscall 的残留 rip，子进程直接跳 `0x40000394` | fork5 日志消失该跳转 |
| `uaspace_fork_copy` 改**全量深拷贝**（去 COW）：32 位子进程在 COW 恢复后跳 ELF 头页 | `serial_fork8_deepcopy.txt` |
| 2MB 大页父映射拆成 512×4KB 私有页（旧代码遇到 PS 直接丢） | `pd1[128] parent=0x3751027 child=0x402D027` |

**仍未过**：子进程第一条指令 `#PF P=0`（`rip=0x5002CAC2`、`CR2` 同址、`cr3=0x2B60000`）。
同一份 pml4 在 fork 时读出 `PD[128]=0x3751027`（present），缺页转储却读到 `PDe=0`，
说明**子进程实际跑的 CR3 与克隆出来的不是同一张**（fork_trampoline 里 `child_pml4`
可能为 0，于是沿用父 CR3），或缺页转储的页表走查本身读错。下一步先打印
trampoline 实际写入 CR3 的值，再决定修 trampoline 还是走 64 位 Xorg。

## 计划调整（建议）
M2-07 验收不限定 Xorg 位数。64 位 fork 路径是本仓库既有、已验证的（shell fork_sig/wait4 门禁），
而 i386 fork 是这次新踩的坑。**Plan A：换 amd64 版 Xorg + fbdev/evdev，直接复用 64 位 fork**；
Plan B：继续修 i386 fork 的 CR3/页表克隆。两者都不改变「真 Xorg、不绕过」的验收口径。

## 第三轮：切换 Plan A（amd64 Xorg，复用 64 位 fork）

原因：i386 fork 的失败点集中在「子进程实际 CR3 与克隆页表不一致」，而 64 位 fork 是本仓库
已验证路径（shell fork_sig/wait4 门禁）。M2-07 验收只要求「真 Xorg 起在 fbdev 上、键鼠可交互」，
不限定 Xorg 位数。i386 fork 的修复降级为 Plan B（Steam 的 32 位游戏链最终仍需要它）。

工具：`tools/fetch_xorg_amd64.py`（bookworm amd64，独立 Packages 索引，避免复用 i386 索引）。
镜像里已有 amd64 运行时：`/lib64/ld-linux-x86-64.so.2`、`/lib/x86_64-linux-gnu/libc.so.6`。

## 第四轮：amd64 Xorg 已能进 ld.so（新卡点）

- 铺入 amd64 Xorg 树（`xorg64amd64`）+ amd64 `xkbcomp`；镜像里已有 amd64 `ld-linux`/`libc`。
- 第一次跑：`ld.so: rtld_setup_main_map: Assertion 'l_libname' failed`。
  根因：`AT_PHDR` 用了「段虚拟地址 + e_phoff」而不是「映像映射基址 + e_phoff」。
  已改为 `g_elf_last_code_start + e_phoff`（`user_process.c` 两处）。
- 第二次跑：ld.so 已进入自身代码，在 `mov (%rdx),%eax`（rdx=0x2A8）缺页终止，
  `rip=0x60008BD0`、`CR2=0x2A8`、`error=0x5`。这是 ld.so 解析动态段（DT_*）时
  拿到了未重定位的偏移量，属于 **ELF 加载器对 PIE/动态段信息填充的下一处缺陷**。
  证据：`serial_amd64_xorg_ldso.txt`。

下一步：
1. 核对 `AT_BASE`（解释器基址 0x60000000）、`AT_ENTRY`、`AT_PHDR`、`AT_PHNUM` 四个值在
   栈上的实际内容，重点看 `DT_STRTAB/DT_SYMTAB` 的 `l_info` 是否落在 0x2A8 这种文件偏移上。
2. 让 ld.so 自己吐错误：`LD_DEBUG=libs,reloc` 环境变量经 argv/envp 传入（内核已支持 envp 到 24 个）。
3. 通过后再面对 fbdev 驱动加载（amd64 版 `fbdev_drv.so` 已在镜像里）。


## 第五轮：amd64 Xorg + XTEST 客户端窗口贯通（2026-12-16）

- 切换 amd64 Xorg 21.1.7，补齐 Linux x86_64 兼容路径：`socketpair(53)`、`shutdown(48)`、
  `epoll_create(213)/epoll_ctl(233)/epoll_wait(232)`、`ppoll(271)`、`sendmsg(46)/recvmsg(47)`。
- `epoll_event` 改为 Linux packed 12 字节布局（events u32 + data u64）；放行 socket fd 的
  `epoll_ctl/fcntl`；Xorg 客户端 fd 的 `EPOLLET` 按 LT 语义放行。
- 修正 Linux `sendto(44)/recvfrom(45)` 映射到 64 位表实际槽位（`SENDTO=143`、`RECVFROM=144`）；
  旧映射落到 64 位表空槽导致 `[SYSCALL64] ENOSYS: 53`。
- 补 `sendmsg/recvmsg` 兼容实现：Xorg 的 XTrans 用 `recvmsg` 读 12 字节 setup；
  `writev/sendmsg` 走 `socket64_send_kbuf`，libxcb 读侧收到 setup 响应（8B+64B）。
- Xorg 启动参数加 `-ac` 并放在内核 argv 16 项上限以内（原命令第 17 项被截断），
  XTEST 客户端成功 `XOpenDisplay`（1024x768 depth=24），创建窗口并逐帧移动绿色条（x=40↔190），
  抓屏可见蓝底窗口、绿色条、橙色方块（`shot_xorg_xtest_x142.png`，原始日志 `serial_xorg_xtest_x142.txt`）。
- 已知限制：`uthread_timer_tick` 仍临时禁用多线程轮转（`if (n >= 2) return;`），
  否则 Xorg input thread 的 `sysretq` RIP 被破坏；已登记 OPEN-M2-07-02，后续必须修复后再恢复轮转。
- 剩余：X11 键鼠事件交互（evdev 输入 → Xorg → 客户端）尚未实测，作为 M2-07 收尾项。

## 第六轮：键鼠交互与 uthread 轮转收口（2026-12-16）

- **恢复 64 位多线程用户态轮转**（关闭 `OPEN-M2-07-02` 的临时规避）：
  - 根因 1：uthread 内核栈只有 4KB，Xorg syscall + 定时器中断帧把栈踩穿，canary 变成
    `0xDEADBEEFCAFEBABE`（x146 `PANIC-0D`）。改为 `pmm64_alloc_pages(16)`（64KB，与
    process64 内核栈同级）。
  - 根因 2：Xorg main/input 两条线程的 `epoll_wait` 在内核循环忙等；CPL0 下定时器 tick
    不切换 uthread，导致同 owner 兄弟线程饿死（x148 卡在 `[CLONE] thread` 之后）。改为
    多线程 owner 的 `epoll_wait` 无事件时 `process64_yield()` 后返回 0（虚假唤醒），
    调用方重试，时间片回用户态生效（x152–x154 逐步跑通 Xorg 主循环与 input thread）。
- **X11 键盘实测通过**：QEMU monitor 注入 47 次 `sendkey a`，`xtest64` 收到
  `[XTEST] KeyPress keycode=38` 共 47 条，无 `Read error`、无 panic
  （`serial_xorg_xtest_key_x157.txt`）。
- **X11 鼠标实测通过**：`mouseprobe`（真实 libX11 客户端）收到 `Motion` 与
  `ButtonPress/ButtonRelease`（按钮 1/3/4 共 46 次），无 panic
  （`serial_xorg_mouse_x160.txt`）。
- 为让 amd64 Xorg 正确读 evdev，修两处 `/dev/input/*` 语义：
  - `struct input_event` 在 x86_64 是 24 字节（64 位 timeval），i386 是 16 字节；
    此前固定按 16 字节输出，libevdev 判 EINVAL 并刷 `HepuKeyboard: Read error: Invalid argument`。
    现按当前进程 env_type 分别打包。
  - `O_NONBLOCK` 下无数据应返回 `-EAGAIN`（不是 0/EOF）。
- 口径：本轮用真实 libX11 客户端 `xtest64` / `mouseprobe` 验证同一 X11 输入链路；
  镜像未铺 `xeyes`/`xclock`。键鼠事件从 QEMU PS/2 → 内核 evdev → Xorg input thread →
  X11 客户端全链路成立。
