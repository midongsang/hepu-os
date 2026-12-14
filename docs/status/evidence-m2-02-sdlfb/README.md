# M2-02 SDL 1.2 fbcon 首帧证据

- 日期：2026-12-14
- 镜像：`/tmp/m1f1.img`（双内核，QEMU `-smp 2`）
- 探针：`/bin/m1_sdlfb.elf`（32 位 i386 raw ELF，不依赖 glibc）
- 命令：串口 shell 中执行 ` /bin/m1_sdlfb.elf`
- 串口关键输出：

```
[SDL] init video
[SDL] driver=fbcon
[SDL] mode=0x500369c0 w=0x00000280 h=0x000001e0 flags=0x00000020 pitch=0x00000a00
[SDL] filled, holding
```

- 截屏：`sdlfb_screendump.png`，1024×768 屏，左上 640×480 区域为 `#FF8000`（SDL
  `SDL_FillRect` + `SDL_Flip`），其余为未覆盖的黑色；采样点 `(320,240)` 为
  `(255,128,0)`。
- 结论：SDL 1.2 的 fbcon 后端在真实 QEMU 中完成 `SDL_SetVideoMode(640,480,32)`
  并成功把 shadow surface 通过 `SDL_Flip` 拷贝到 `/dev/fb0`；M2-02 首帧门槛通过。

## 根因记录

`fb_fix_screeninfo` 的 `line_length` 偏移写错：i386 是 44，x86_64 是 48；内核原先
按 52（x86_64 的 `mmio_start` 低 4 字节）写入，SDL 读取到 0，导致 video surface
`pitch=0`，`SDL_Flip` 只写到左上角一个像素。改为同时写 44/48 后，`SDL` 读到
`pitch=0x1000`，整帧写入 LFB。
