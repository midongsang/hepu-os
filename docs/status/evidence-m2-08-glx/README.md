# M2-08 GLX 接 Xorg（Mesa 软件 GLX）— 已通过（2026-12-16）

## 验收结果

- **`glxgears` 在真实 Xorg 里 30fps+**：稳定 **34.6–37.8 FPS**（1024×768，Xorg + Mesa 10.3.2 classic swrast / llvmpipe）。
- `GL_RENDERER = Gallium 0.4 on llvmpipe (LLVM 3.5, 128 bits)`
- `GL_VERSION = 3.0 Mesa 10.3.2`
- `GL_VENDOR = VMware, Inc.`
- 窗口截图确认三只齿轮（红/绿/蓝）已由 X 客户端 GLX 实际渲染到 fbdev：
  `shot_glxgears_x205.png`
- 完整串口证据：`serial_glxgears_x205.txt`

## 关键修复

1. **`glXSwapBuffers` 后 Xorg 断开客户端**：
   `sys_recvmsg64()` 已经向用户缓冲区拷贝了一部分数据后，如果下一次
   `socket64_recv()` 返回 `-EAGAIN`，旧逻辑把总返回值改成 `-1`；Xorg 读
   `PutImage` 大请求时误判客户端连接读错误，随后 `epoll_ctl DEL + shutdown + close`。
   改为保留已读字节并返回已读长度后，`glxprobe` 60 帧 `glXSwapBuffers` 全部成功
   （x188/x189）。
2. **GLX 路径性能（QEMU TCG 下）**：
   - 每进程独立 `mmap` arena 游标（`user_process.c` / `fs_mm_sys.c`），避免多进程映射互相踩。
   - `sys_writev()` 的 socket 分支直接 `socket64_send()`，不再每 512B 做一次
     `copy_from_user + send_kbuf` 循环。
   - `copy_from_user` / `copy_to_user` 改为 8 字节块拷贝 + 尾部字节。
   - socket 接收环从 64KB 扩到 512KB，并改为首次收发时按需 `kmalloc`，`free_sock` 释放。
   - socket `fcntl` nonblock 语义、`F_GETFL/F_SETFL`、对端关闭 `rx_closed` 与 poll
     `HUP/POLLOUT` 修复；`sys_read` socket 走 `socket64_recv_block`。
3. **llvmpipe 单线程**：测试副本 `glxgears` 设置 `LP_NUM_THREADS=0`、
   `GALLIUM_DRIVER=llvmpipe`，并在 `XOpenDisplay(":0")` 上重试；
   多线程默认约 12–13 FPS，单线程提升到 35–37 FPS。

## 回归（M2-07 默认 `xrun.sh`）

同一镜像重跑默认 `Xorg + /bin/xtest64`（x207）通过：`XOpenDisplay` 1024×768 depth=24，
窗口条逐帧 `x=40↔190`，`[XTEST] done`。
证据：`serial_xorg_xtest_regress_x207.txt`。

## 复现

```sh
cd ~/hepu-cache
# 镜像中 /xrun.sh 当前为 Xorg + /bin/xtest64；GLX 测试脚本是 /xrun_glxgears.sh
# （Xorg + /bin/glxgears -info）
./runx.sh ~/hepu-cache/logs/xNN.log 95 125
```

## 仍未关闭（不掩盖）

- `glxprobe` 退出时偶发用户态 `vector=0`（`rip=0x6425D76D`），Xorg 退出后内核
  出现 `PANIC-0D`；不影响 60 帧 swap 和 glxgears 验收，但需作为独立遗留项收口。
  已登记 `docs/status/OPEN_BUGS.md`。
- 首次重建镜像后偶发 `/bin/dash` 报
  `libc.so.6: failed to map segment from shared object`，串口紧跟
  `ext2_64 ... lba=... ret=0xFFFFFFFFFFFFFFFF`（x201/x203/x206）；同镜像重跑
  x202/x204/x207 正常，已登记为 OPEN-M2-08-02 待定位。