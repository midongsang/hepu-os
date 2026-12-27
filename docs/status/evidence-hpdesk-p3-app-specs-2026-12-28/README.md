# P3 每应用布局规格与能力闸门验证证据（2026-12-28）

对应状态文档：[HPDESK_P3_APP_LAYOUT_SPECS_2026-12-28.md](../../HPDESK_P3_APP_LAYOUT_SPECS_2026-12-28.md)

## 环境与镜像

- 构建机：Linux 云主机 `vm`，QEMU 1024×768、`-smp 2`、TCG 软件渲染。
- 最终 clean 构建产物哈希见 `image-sha256.txt`：`hepu64_single.img` `2697fcf3…a982`、`rootfs.ext2` `2bc7adce…d5f4`、`user/build/udesk64.elf` `97c0c82e…e8b8`、`desk_shell.c` `ef8c1123…5287`；内核源码未改，`hepu-kernel64.bin` 仍为 `ca4a9cd3…c8fa`。`udesk64.elf` PT_LOAD RW MemSiz `0xc59611`（约 12.35 MiB）低于 16 MiB 限制。
- 最终 fixture `final-spec100.img`、`final-spec200.img` 均由 `/tmp/p26/mkfix.sh` 从最终 `/tmp/hepu64_build/rootfs.ext2` 生成（不提交镜像，只留脚本与哈希）。

## 交互与截图（100% 18 张 + 200% 14 张）

`run_specs.py` 通过 QMP 注入鼠标/键盘事件并读取串口日志校验布局、缩放、全屏拒绝/允许与排序。PNG 位于 `screens-100/`、`screens-200/`；原始 PPM 未归档。

- **100% 默认（`screens-100/`，18 张）**：空闲桌面 → 侧栏展开顺序（Terminal/Files/Settings/Editor/Calculator/Notes/Tasks/About/System Tools）→ 启动器 rank 顺序 → Settings 600×560 全量外观页完整可读 → F8 全屏被拒绝（`fullscreen denied win=1 app=SETTINGS reason=no-fullscreen-cap src=F8`）→ Tasks 680×480 → 最大化 1012×630 → Calculator 340×440 → 拖角缩到最小 300×380 → Terminal 720×460 → F8 全屏允许/退出 → 拖角缩到最小 480×300 → Editor 820×560（移除旧 800×600 上限）→ Files 780×500 → Notes 560×460 → About 620×440 → System Tools 760×500 → Dock 悬停按 `dock_order=0,1,3,6,5,4,7` 显示 7 图标。
- **200% 默认（`screens-200/`，14 张）**：逻辑 512×384 下逐一启动 9 个内置应用，全部 `actual ≤ 488×258` 且按逻辑屏重算 min（如 Terminal min 480×254、Settings min 480×254、Notes min 400×254、Calculator min 300×254）；Settings F8 拒绝，Terminal F8 全屏 512×384 允许并可退出；200% 紧凑侧栏/启动器 rank 排序与 100% 一致。
- 启动日志：`[DESK-SHELL] app specs n=9 launcher_order=0,1,3,6,5,4,2,7,8 dock_order=0,1,3,6,5,4,7 dock_count=7`；每个内置应用连接打印 `layout app=<TITLE> win=<id> scope=builtin default=WxH min=WxH actual=WxH fs_modes=0x.. maximizable=.. launcher_rank=.. dock_rank=.. req=WxH`，`req` 为 app 自带 hint（本轮已同步为与规格表相同的默认尺寸），桌面权威尺寸来自规格表。

## 日志与关键结果

- 串口：`serial-100.log`（77,017 字节）、`serial-200.log`（68,319 字节）；两组 `PANIC|EXCEPTION|STACK SMASH|General protection|Page Fault` 计数均为 0；100% 含 Settings/Calculator 的 `fullscreen denied`，200% 含 Settings 的 `fullscreen denied`。
- 脚本 stdout：`stdout-100.out`、`stdout-200.out`，末行分别为 `OK 100`、`OK 200`。
- 构建/镜像：`build-user-clean.log`、`build-user.log`、`build-kernel.log`、`make-image.log`（0 error，3 条既有 warning：`statprobe.c`×2、`legacy/libtest.c`×1）。
- 门禁：`gate-spec-shell.log` PASS、`gate-spec-desktop.log` PASS；`audit-ui-layout.log` `AUDIT: PASS (0 error, 0 warning)`；`gen-syscall-doc-check.log` PASS（`registered=154 semantic=113 external=39 enotsup=2`）；`check-docs.log` `warns=0 errors=0`（同步文档前记录，同步后本地复跑通过）。

## 复跑步骤

1. 在仓库根执行 `make -C user clean && make -C user -j4`、`make -C kernel/arch/x86_64 -j4`、`bash tools/make_single_img64.sh`（工具链环境变量 `TC=/home/user/Doubao/chats/38452875115179010/.toolchain/pkg/root2`）。
2. 以 `mkfix.sh base100`/`base200` 生成两组 fixture。
3. 使用 `run_specs.py <fixture> 100|200 <输出目录>` 分别执行交互并输出截图与串口。
4. 运行 `gate64.py --mode shell/desktop --smp 2`、`audit_ui_layout.py`、`gen_syscall_doc.py --check`、`check_docs.py`。
