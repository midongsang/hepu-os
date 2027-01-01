# drvupd 收口证据（2027-01-01）

源码基线：`30c46a28` + 工作区 drvupd WIP + 本次修复（`OPEN-HYG-STATIC-DRVUPD-01`、`OPEN-TOOL-CONCURRENCY-CHECK32-01`）。

## 文件

- `online-serial.log` / `online-markers.txt`：QEMU 6.2 TCG SMP2，`-nic user,model=e1000`，测试版 `HEPU_DRVUPD_URL` 指向宿主 `127.0.0.1:44665`（仅测试构建临时修改，发布源码仍为默认 `http://10.0.2.2:8081/drivers/index.txt`）；`[DRVUPD] fetch ok: 243 body bytes`、解析 4 条有效记录、`notify ... Found 4 driver updates`。
- `failed-serial.log` / `failed-markers.txt`：测试服务 404/断开，`fetch rc=-3`、`reason=http_failed`、`notify ... Driver store unreachable (network required)`。
- `restrict-serial.log` / `restrict-markers.txt`：`-nic user,model=e1000,restrict=on`，DHCP 得 10.0.2.15 但网关 0.0.0.0，HTTP rc<0 → `http_failed` → 不可达通知。
- `build-kernel.log` / `build-user.log` / `build-image.log`：干净 worktree 构建日志（64 位内核 rc=0、用户态 rc=0、单镜像 rc=0）。
- `hashes.txt`：构建产物 sha256（内核、`drvupd.elf`、`udesk64.elf`、测试发布镜像）。
- `gate64-desktop.log` / `gate64-shell.log` / `qemu-smoke.log` / `p1-5-timezone.log`：发布默认 URL 镜像门禁输出（desktop/shell `--smp 2` PASS、QEMU smoke PASS、P1-5 timezone smoke PASS）。
- `check32-concurrent-a.log` / `check32-concurrent-b.log`：`tools/check32.sh` 两路并发（VNC 51/52、不同输出）均 `NONBLACK=2073572`、rc=0。

## 边界

- 未单独执行 drvupd 并发 HTTP 对抗探针；`wrap_driver_repo_fetch()` 已改为每次调用 `kmalloc/kfree`，与 `wrap_weather_fetch()` 同构。
- 未单独运行态隔离 `eth64_get_ip()==0 → -2/no_ip` 分支（无链路时桌面不拉起 worker）；`restrict=on` 仍取得 DHCP 租约并走 `http_failed`。
