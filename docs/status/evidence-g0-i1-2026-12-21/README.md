# G0 / I1 实测串口证据（2026-12-21）

- `serial_g0_xash_session.log`：HepuOS QEMU 2GB 启动，`/sdlinput_cmd=/bin/dash /usr/bin/xash-session.sh`；脚本走 `/root/xash` 兼容布局，成功起 Xorg、xwait、xash3d，llvmpipe/X11 初始化到主菜单（UI_LoadProgs / 字体渲染）。本次未自动发送 quit，因此退出清理路径尚未由该日志覆盖。
- `serial_i1_hepkg_qemu.log`：HepuOS QEMU 512MB 启动，自测脚本调用真实 `/usr/bin/hepkg`：doctor → install HUG2 demo → list → info → 运行安装后的 ELF → 重装 → 保留 `/cfg` → remove → 校验目录删除与 `/cfg` 保留 → doctor。全部 `RC=0`、`HEPKG_QEMU_DONE`。
- 说明：测试用 3GB ext2 盘由 `.m5work/img65fix.img` 手动注入 HEPKG_BIN 与脚本；默认 256MB 镜像构建已另行验证包含 `/usr/bin/hug`、`/usr/bin/hepkg`、`/usr/bin/xash-session.sh`。
