# P3 灵动岛展开态验证证据（2026-12-28）

对应状态文档：[HPDESK_P3_DYNAMIC_ISLAND_EXPANDED_2026-12-28.md](../../HPDESK_P3_DYNAMIC_ISLAND_EXPANDED_2026-12-28.md)

## 环境与镜像

- 构建机：Linux 云主机 `vm`，QEMU 1024×768、`-smp 2`、TCG 软件渲染。
- 最终镜像/产物哈希见 `image-sha256.txt`：`hepu64_single.img` `352dc821…62bdc`，`user/build/udesk64.elf` `1d2fc94c…daef3`，`desk_shell.c` `10d351f1…a2b9e`，内核未改 `ca4a9cd3…5c8fa`。
- 三组 fixture 均由 `mkfix.sh` 从同一最终 `/tmp/hepu64_build/rootfs.ext2` 生成（不提交镜像，只留脚本与哈希）：
  - `final-base100.img`：默认 100%，`skip_oobe=1`。
  - `final-base200.img`：默认 200%（`/data/k2_uiscale=200`、`auto=0`）。
  - `final-custom100.img`：非默认 UI 配置 100%（`bar=40 island=140x30/18 weather=176,190 160x130/28/14 clock=90,150/40/16 sidebar=30,64 300x440 cc=420x460 dock_margin=24 radius=8 fonts=11/13/17`）。

## 交互与截图（每组 7 张，共 21 张）

`run_ui.py` 通过 QMP 注入鼠标/键盘事件，并轮询 `serial.log` 等待 `island t=100 target=100` 或 `island t=0 target=0` 后再等 0.35s 截图（避免 QEMU TCG 下玻璃模糊导致动画慢于固定 sleep 而拍到中间帧）。

每组流程：
1. 解锁进入空闲桌面：`01-<组>-idle.png`（收起态时钟岛）。
2. 点击顶栏时钟岛 → 2s 后：`02-<组>-expanded.png`、`03-<组>-expanded-live.png`（展开 360×120，时间/日期/天气/CPU/MEM/WiFi）。
3. 点击岛内 → 收起：`04-<组>-collapsed-click.png`。
4. 再展开后点击外部 → 收起：`05-<组>-collapsed-outside.png`。
5. 再展开后按 ESC → 收起：`06-<组>-collapsed-esc.png`。
6. 再点开：`07-<组>-expanded-again.png`。

像素点击坐标：`base100` 岛 (512,24)、岛内 (512,70)、外部 (300,300)；`base200` 岛物理 (512,48)（逻辑 256,24）、岛内物理 (512,140)（逻辑 256,70）、外部 (200,500)；`custom100` 岛 (512,28)、岛内 (512,80)。

## 日志与关键结果

- 串口：`serial-100.txt`、`serial-200.txt`、`serial-custom100.txt`；每组含 4 次 `island expanded=1 target=100 source=topbar-clock` 与 3 次收起（`island-click` / `outside-click` / `esc`）、逐 tick `island t=... target=...`、`overlay close key=ESC`、`glass slot=1 blur=...`。三组 `PANIC|EXCEPTION|STACK SMASH|General protection|Page Fault` 计数均为 0。
- 脚本 stdout：`stdout-100.out`、`stdout-200.out`、`stdout-custom100.out`（每组全流程无异常结束并打印 `OK <fixture>`；具体交互断言以串口事件与截图为准）。
- 构建/镜像：`build-user-clean.log`、`build-user.log`、`build-kernel.log`、`make-image.log`（0 error，3 条既有 warning：`statprobe.c`×2、`legacy/libtest.c`×1）。
- 门禁：`gate-shell-smp2.log` PASS、`gate-desktop-smp2.log` PASS；`gen-syscall-doc-check.log` PASS（`registered=154 semantic=113 external=39 enotsup=2`）；`check-docs.log` `warns=0 errors=0`（同步文档前的当轮记录，同步后本地复跑通过）。

## 复跑步骤

1. 在仓库根执行 `make -C user clean && make -C user -j4`、`make -C kernel/arch/x86_64 -j4`、`bash tools/make_single_img64.sh`（需要工具链环境变量，见状态文档/构建日志路径）。
2. 以 `mkfix.sh` 生成三组 fixture（脚本内默认使用 `/tmp/hepu64_single.img` 的 rootfs）。
3. 使用 `run_ui.py` 分别对三组 fixture 执行交互并输出到目标目录。
4. 运行 `gate64.py --mode shell/desktop --smp 2`、`gen_syscall_doc.py --check`、`check_docs.py`。
