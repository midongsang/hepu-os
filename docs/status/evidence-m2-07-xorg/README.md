# M2-07 真 Xorg on fbdev — 进行中（未收口）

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
