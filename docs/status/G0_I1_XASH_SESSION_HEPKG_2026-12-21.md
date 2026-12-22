---
title: "G0 / I1 状态：Xash 会话脚本与真 hepkg（2026-12-21）"
status: active
updated: 2026-12-21
owner: status
---
# G0 / I1 状态：Xash 会话脚本与真 hepkg（2026-12-21）

> 范围：`XASH_DESKTOP_LAUNCH_PLAN_2026-12-21.md` 的 **G0**（启动脚本固化）与 `LINUX_SOFTWARE_INSTALL_PLAN_2026-12-21.md` 的 **I1**（真 `hepkg` 安装器 CLI）。不包含 G1 桌面入口、G2 可玩输入/退出、I2 桌面注册、I3 HUG3。

## 已完成

1. **G0 启动脚本**：新增 `rootfs/usr/bin/xash-session.sh`（mode 755）
   - 默认 app 目录 `/data/apps/cs16/{xash,hlds2}`，不存在时回退旧测试布局 `/root/xash` + `/root/hlds2`；
   - 清理 `/tmp/.X0-lock`、`/tmp/.X11-unix/X0`（用 `/bin/rm` 或 `/bin/busybox rm -rf` 回退）；
   - 启动 Xorg → `/bin/xwait` 或 30 秒 socket 轮询（带超时）→ 启动 xash3d；trap EXIT/INT/TERM/HUP 结束 Xorg 并清锁；
   - 设置 `HOME`（有 `/cfg` 时 `/cfg/cs16`，否则 `/tmp`）、llvmpipe/GL 环境变量、udev 禁用，日志前缀 `[XASH-SESSION]`；
   - **guest ABI 注意**：本测试镜像的 dash `[ -x ... ]` 对所有可执行文件都返回假（`test -x` 路径可能未实现 X_OK），脚本判可执行文件存在改用 `[ -f ... ]`；后续应核查内核 `access()`/`stat` 的 X_OK 语义。
2. **I1 真 hepkg**：`tools/hug/hug.c` 扩展为 `hug`/`hepkg` 同一二进制
   - `hepkg install <file.hug>`：仅接受 HUG2，检查 `/data` → 校验包 → 写到 `/data/apps/.staging/<app_id>.<pid>` → 写 manifest/资源/入口（fsync）→ 旧目录改名回滚保护 → 原子改名正式目录 → 更新 `/data/apps/registry.tsv`；
   - `hepkg list/info/remove/doctor`；`remove` 默认保留 `/cfg/<app_id>`，`--purge` 才删；
   - 数据/配置根可用 `HEPKG_DATA_ROOT`/`HEPKG_CFG_ROOT` 覆盖（宿主测试用）。
3. **镜像/构建接入**
   - 新增 `tools/build_hepkg.sh`（musl-gcc 静态构建 `build_x86_64/hug`）与 `tools/hug/gnu_abi_note.S`；
   - `tools/make_single_img64.sh` 的 loop 与 debugfs 两条分支都写入 `/usr/bin/hug`、`/usr/bin/hepkg`、`/usr/bin/xash-session.sh`、`/usr/src/hug/hug.c`，并建 `/data/apps`、`/data/Packages`、`/cfg`（有 musl-gcc 时自动构建 hepkg；没有则 WARN 跳过）；
   - 删除旧假桩 `user/apps/hpkg/hpkg.c`（不再保留“打印成功但未安装”的实现）。

## 实测证据

- **I1 真机（QEMU 512MB, 真实 HepuOS 内核）**：`docs/status/evidence-g0-i1-2026-12-21/serial_i1_hepkg_qemu.log`
  - `SUMMARY entries=0 missing=0 staging=0 OK` → `HUG2 INSTALL OK app_id=com.hepu.demo` → `hepkg list` 输出 demo 行 → `hepkg info` 打印 manifest → `/data/apps/com.hepu.demo/bin/demo --version` 运行 `RC=0` → 重装 `RC=0` → `/cfg/com.hepu.demo/save.txt` 保留 → `remove` 删除应用目录并保留 cfg → 最终 doctor `OK`、`HEPKG_QEMU_DONE`。
  - 注：测试脚本里 `[ -x /data/apps/com.hepu.demo/bin/demo ]` 因 guest `test -x` 问题输出 `HEPKG_ENTRY_EXISTS=0`，但紧接着实际 exec 该文件成功，证明安装权限/内容正确；不是 hepkg 失败。
- **G0 真机（QEMU 2GB）**：`docs/status/evidence-g0-i1-2026-12-21/serial_g0_xash_session.log`
  - 通过 `/bin/dash /usr/bin/xash-session.sh` 启动：`legacy app layout /root/xash` → `start display=:0` → `xorg pid=5` → `x ready` → `launching xash3d` → `Video: SDL` / `Video driver: x11` / `Video: llvmpipe` → `Renderer libref_gl.so initialized` → `UI_LoadProgs` → 字体渲染，进入主菜单。
- **默认镜像构建**：`bash tools/make_single_img64.sh` 返回 0；`debugfs` 检查 `rootfs.ext2`：`/usr/bin/hug` 084512B、`/usr/bin/hepkg` 084512B、`/usr/bin/xash-session.sh` 4695B（均 0755），`/usr/src/hug/hug.c` 存在，根目录校验通过。
- **宿主 hepkg 闭环**（此前同轮已跑）：临时 root 下 pack/verify/install/list/info/reinstall/remove(保留 cfg)/doctor 全部通过。

## 未完成 / 未验证

1. **G0 退出清理与重复 2 次**：本次 G0 QEMU 到主菜单后直接结束 QEMU，未发送 `quit`，因此 trap 清 Xorg/锁、返回 shell 的退出路径尚未实测；测试盘 base 镜像里 `/bin/busybox` 读取异常（`exec ERROR: Cannot read file`），且 `/tmp/.X0-lock` 是历史残留目录（已手动清理），所以 busybox 清理回退在此测试盘未验证。
2. **G0b 独立 3GB 游戏镜像构建脚本** 未写（默认 256MB 镜像已接入脚本与 hepkg，但不含 Xorg/xash/CS 资源；CS 版权资源不入库）。
3. **G1** 未开始：`hpdesk` 无 `HS_APP_GAME` 图标/点击入口、无桌面停渲染/输入与 `hepu_exec` 会话切换。
4. **G2** 未验证/未修：鼠标视角、New Game 点击、正常退出、Xorg 退出后桌面恢复；1GB OOM 仍未修。
5. **I2–I6** 未开始：桌面读 `registry.tsv`、CS 迁 `/data/apps/cs16`、HUG3 多文件包、软件窗口、`.deb` 导入、签名/在线源；hepkg 当前只支持 HUG2，尚未做 manifest `package_sha256` 校验、min_memory 提示和 `registry.tsv` 行完整性校验。

## 下一步

按路线先做 **G1 + I2（合并）**：`hpdesk` 增加游戏入口并抽统一 `hs_app` 启动映射；读 `/data/apps/registry.tsv` 注册外部应用；点击 CS 时停桌面渲染/输入 → `hepu_exec("/bin/dash", ["/usr/bin/xash-session.sh"])` → 返回后恢复桌面；随后 G2 验证输入/退出并补 G3 门禁。
