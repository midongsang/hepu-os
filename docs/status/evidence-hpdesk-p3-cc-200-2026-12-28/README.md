# P3 控制中心 100%/200% 三页复验与 Audio 卡片裁切修复证据（2026-12-28）

对应状态文档：[HPDESK_P3_CC_200_READABILITY_2026-12-28.md](../../HPDESK_P3_CC_200_READABILITY_2026-12-28.md)

## 环境与镜像

- QEMU 1024×768、`-smp 2`、TCG，`HEPU_GUEST_MEM=512M`。
- 本轮修改 `user/apps/desk_shell/desk_shell.c`（仅 Audio 无设备卡片两行文案改用 `draw_text_shrink`，修复 100% 默认宽度下 `SYS_SYSTEM_STATUS REPORTS NO AC97.` 末字被卡片右边框裁切），重新 clean 构建用户态并重建镜像；内核未改。
- 最终镜像/hash 见 `image-sha256.txt`：`hepu64_single.img` `e985e942…4c1`、`rootfs.ext2` `88f3ff6c…dc3`、`udesk64.elf` `c8676b03…f04c2`、`desk_shell.c` `427cb1f6…2cd67`、内核 `ca4a9cd3…c8fa`。
- 夹具：`mkfix.sh base100` / `base200` 从 `/tmp/hepu64_build/rootfs.ext2` + `/tmp/hepu64_single.img` 生成 `base100.img` / `base200.img`，设 `skip_oobe=1`，200% 夹具另写 `/data/k2_uiscale=200` 与 `/data/k2_uiscale_auto=0`；夹具镜像不提交。

## 截图（100% 4 张 + 200% 4 张）

`run_cc100.py` / `run_cc200.py` 启动后点击桌面中央进入，点顶栏齿轮打开控制中心，依次点击左侧 `DEVICES` / `AUDIO` 导航并在截图前把光标移到空白处，避免光标遮挡标签。

- `screens-100/`：`01-idle-100.png` 默认桌面；`02-cc-quick-100.png` QUICK CONTROLS 首屏；`03-cc-devices-100.png` DEVICES 四行；`04-cc-audio-100.png` AUDIO 页修复后 `SYS_SYSTEM_STATUS REPORTS NO AC97.` 与 `VOLUME AND MUTE ARE DISABLED.` 完整显示，末字不再贴/越右边框。
- `screens-200/`（逻辑 512×384）：`01-idle-200.png` 200% 空闲桌面；`02-cc-quick-200.png` 6 状态砖 + VOLUME 无重叠截断；`03-cc-devices-200.png` 四行真实设备 + `OPEN SETTINGS` / `TASK MANAGER` 与页脚 `POWER...` / `NOTIFICATIONS (0)` 无重叠；`04-cc-audio-200.png` 大号 `NO AC97 DEVICE`、MUTE 按钮与紧凑 `OUTPUT DEVICE` 卡片三行完整，卡片底边在页脚按钮上方，无裁切/重叠。

## 日志与门禁

- 串口 `serial-100.log`（21,802 字节）、`serial-200.log`（20,096 字节）：`ui_scale geometry 1024x768 logical=1024x768` / `logical=512x384`；`topbar click=gear control_center=1 page=0`；`cc page=1 name=DEVICES`、`cc page=2 name=AUDIO`；`PANIC|EXCEPTION|STACK SMASH|General protection|Page Fault` 计数均为 0。
- stdout：`stdout-100.out` `OK CC100`、`stdout-200.out` `OK CC200`。
- 构建：`build-user-clean.log` rc=0（0 error，3 条既有 warning）；`make-image.log` rc=0。
- 门禁：`gate-shell.log` `GATE64-SHELL smp=2: PASS`、`gate-desktop.log` `GATE64-DESKTOP smp=2: PASS`、`audit-ui-layout.log` `AUDIT: PASS (0 error, 0 warning)`、`gen-syscall-doc-check.log` `SYSCALL_ABI: PASS registered=154 semantic=113 external=39 enotsup=2`；`check-docs.log` 0 error/0 warn。

## 复跑步骤

1. 仓库根 `make -C user clean && make -C user -j4` + `bash tools/make_single_img64.sh`（工具链 `TC=/home/user/Doubao/chats/38452875115179010/.toolchain/pkg/root2`）。
2. `bash mkfix.sh base100 /tmp/p28/base100.img`、`bash mkfix.sh base200 /tmp/p28/base200.img`。
3. `python3 run_cc100.py /tmp/p28/base100.img /tmp/p28/out100`、`python3 run_cc200.py /tmp/p28/base200.img /tmp/p28/out`。
4. `python3 tools/regress/gate64.py --mode shell/desktop --smp 2 --img /tmp/hepu64_single.img --workdir <dir>`、`python3 tools/audit_ui_layout.py`、`python3 tools/gen_syscall_doc.py --check`、`python3 tools/check_docs.py`。

## 边界

- 仅复验 100% 与 200% 控制中心三页；125%/150% 与自定义配置叠加未重拍。
- 无 AC97 硬件时 AUDIO 页走 `NO AC97 DEVICE` 分支；真实音频设备/可拖动音量条分支仍依赖带 AC97 的 QEMU 或真机，本切片未新增覆盖。
- 修复仅影响 AUDIO 页无设备卡片的 100% 宽高分支，未改控制中心几何/命中逻辑。
