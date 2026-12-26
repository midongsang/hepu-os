---
title: "hpdesk 能力迁入 S3b（切片 5）：ring3 拼音 IME + Settings Input 后端 + 锁屏揭示/解锁淡出 + CJK 字体扩充 + ext2 SMP 并发修复"
status: active
sys_version: 0.69.1
updated: 2026-12-27
owner: status
source_of_truth: docs/planning/DESKTOP_APPEARANCE_MIGRATION_2026-12-26.md
---
# hpdesk 迁入 S3b 切片 5：ring3 拼音输入法与锁屏淡出（2026-12-27）

> 范围：64 位 ring3 唯一桌面 `/bin/udesk64.elf`（`desk_shell`）、内置 GUI 应用、64 位内核输入 ABI 与 64 位 ext2。承接 S3b 切片 4（CJK 字体回退 + 中英文切换，[S3b4 状态](HPDESK_SHELL_S3B4_CJK_LANG_RING3_2026-12-27.md)）；`hpdesk.c` 仍为基线/参考，32/64 内核不合并。本切片交付 **ring3 全局拼音输入法（模式/候选/翻页/鼠标点选/词频/配置持久化）与 Settings Input 页真实后端、锁屏揭示/解锁淡出动画、CJK 字体扩充到 3813 字**，并修复本轮测试中暴露的 **64 位 ext2 SMP 并发元数据损坏**。S3b 切片 1–5 主体完成；`OPEN-DESK-TZ-01` 等既有 P2 仍开放，S3c/S3d-2/S3e 未迁，不宣称桌面迁移整体完成。

## 1. 内核输入：修饰键状态随 KEY 事件上报

- `kernel/include/input_uapi.h` 新增 `INPUT_UAPI_MOD_CTRL/SHIFT/ALT/WIN/MASK`（高 8 位保存修饰键状态）。
- `kernel/arch/x86_64/sys_input64.c`：键盘 KEY 事件 `ev.buttons` 高 8 位携带当前 Ctrl/Shift/Alt/Win 修饰状态；鼠标事件仍用低 8 位按键位。
- `user/libhepu/include/hepu/input.h` 新增 `HEPU_MOD_*` 位定义，用户态据此检测组合键（本切片用于 `Ctrl+Space` 切换中/英输入模式）。

## 2. desk 协议与 ring3 IME 库

- `user/libhepuui/include/hepu/desk.h`：新增 `HDESK_MSG_TEXT_CARET=9`（文本目标上报光标位置）、`HDESK_EV_TEXT=4`（IME 提交文本事件）；新增 `hdesk_poll_event_ex()`、`hdesk_set_text_caret()`；定义 `HUI_IME_CFG_PATH "/data/ime.conf"` 与 `hui_ime_cfg_load/save`。
- `user/libhepuui/src/desk_client.c`：实现扩展事件轮询、文本光标上报与对应消息发送。
- 新增 `user/libhepuui/src/ui_ime.c`：把内核侧 `kernel/shared/ime/ime.c` 的词库/候选逻辑移植到 ring3，新增模式切换、候选分页、候选点选、词频累计与 `/data/ime/freq.txt` 持久化；空候选时保留原始拼音提交。
- 新增 `user/libhepuui/src/ui_ime_cfg.c`：读写 `/data/ime.conf`（`mode=zh|en`、`candidates=5|7|9`、`freq=on|off`），写失败打印 `[IME-CFG] open FAIL ...` / `write ... FAIL`。
- `user/Makefile`：`ui_ime.c`、`ui_ime_cfg.c` 与共享 `ime_data.c`、`ime_data_table.c` 编入 `libhepuui.a`。
- `user/libhepuui/src/ui_lang_catalog.h`：新增 7 条 Input 页/IME 相关文案，共 **537** 条。

## 3. `desk_shell.c`：全局 IME 与锁屏淡出

- 全局 IME 状态由 `desk_shell` 维护：启动读取 `/data/ime.conf`（默认 `mode=en candidates=9 freq=on`），每 32 tick 轮询配置变化；`Ctrl+Space` 切换中/英模式并写回 `/data/ime.conf`、通知所有客户端重载。
- 组合串与候选条：深色条 `0x12161D` + accent `0xC9A96E`，尺寸 560×62，跟随当前文本目标上报的光标、位于标题栏下方；数字键 `1–9` 选候选，`0` 翻页，鼠标可点击候选；词频开启时提交写入频率表。
- 无候选时按空格/回车把原始拼音作为文本提交，使中文模式下仍可输入英文 shell 命令。
- 锁屏、OOBE、口令输入框不进入 IME；`lock_enter` / `unlock` 调用 `ime_reset_all()` 清空组合状态。
- 锁屏揭示与解锁淡出：`LOCK state: lock -> login (click)` 后 320 ms 登录界面揭示；认证成功后 320 ms 桌面淡入。日志标识 `reveal done (login ui)`、`fade mid (desktop 52% visible)`、`state: login -> desktop (unlock fade done)`；时间基准为 `SYS_LNX64_CLOCK_GETTIME` MONOTONIC，`lock_buf_surf` 通过 `SYS_BRK` 分配。

## 4. 文本目标接入：Editor / Notes / Terminal / shell

- `user/apps/k2apps/editor_gui.c`、`notes_gui.c`：改用 `hdesk_poll_event_ex()`，支持 UTF-8 文本插入、按完整 UTF-8 字符安全退格、向 `desk_shell` 上报光标位置（`hdesk_set_text_caret`）、处理 `HDESK_EV_TEXT` 提交。
- `user/apps/k2apps/terminal_gui.c`：`line_cells()` 按 ASCII 1 格 / CJK 2 格计算显示宽度，`put_char()` 支持 UTF-8 输出与换行；上报行尾光标；`HDESK_EV_TEXT` 把提交文本送入 `send_input`。
- `user/shell.c`：交互输入退格按 UTF-8 codepoint 回退，避免截断多字节汉字；命令解析接受 UTF-8 参数。
- 验证覆盖：Editor 用鼠标点候选 2 提交“你好吗”、`shi` 翻页到 `2/10` 后选 1 提交“时”；Terminal 输入 `echo ` + `nihao` → “你好”，UTF-8 退格后回车输出“你”；Notes 输入“你好”“中文”并按整字退格。

## 5. Settings `Input` 页真实后端

- `user/apps/k2apps/settings_gui.c`：Input 页从占位改为三行真实控件——输入法模式 `English`/`简体中文`、每页候选 `5`/`7`/`9`、记住词频 `关`/`开`，并显示 `Ctrl+Space` 切换提示与 `/DATA/IME.CONF` 说明。
- 点击即写 `/data/ime.conf` 并通知 `desk_shell`；Settings 每 32 tick 刷新，以反映用户在桌面按 `Ctrl+Space` 切换后的模式；日志 `[SETTINGS-GUI] ime set-mode/set-candidates/set-freq ... save=ok|FAIL` 与 `ime reload ...`。
- 其余输入设备项（键盘重复率/鼠标灵敏度/滚轮等）仍未接 ring3 后端，页面如实保留提示；Settings System 的日期时间/服务与启动/存储与更新仍为既有边界。

## 6. CJK 字体扩充：3813 字

- 旧 `HepuCJK.ttf` 仅 829 字，无法覆盖 IME 词库；以 `/usr/share/fonts/truetype/droid/DroidSansFallbackFull.ttf`（Apache-2.0）为主体，并合入仓库 `kernel/fonts/DejaVuSans.ttf` 中缺失的标点（upem 2048→256），生成新的 `kernel/fonts/HepuCJK.ttf`：
  - 大小 **678,624 B**（旧 214,968 B）；**3813** 个非 ASCII 映射字符；仅保留 `cmap/glyf/head/hhea/hmtx/loca/maxp` 表；无复合字形（`composites=0`）。
  - 生成脚本 `tools/fonts/build_hepu_cjk.py`（断言 `size<=760KB`、`composites=0`、`uncovered=0`；Droid 路径可由 `DROID_FALLBACK_TTF` 覆盖）。
- `user/libhepuui/src/ui_draw.c`：`HUI_CJK_BUF_SIZE` 从 256 KB 扩到 704 KB 以容纳新字体。
- 每个引用 `libhepuui` 的应用静态 BSS 约增加 452 KB；QEMU 1024 MB 下正常，未做低内存压力测试。

## 7. 本轮修复：64 位 ext2 SMP 并发元数据损坏

- **现象**：`freq_probe` 首轮中 Settings 保存 `/data/ime.conf` 返回 `save=ok`，随后 `desk_shell` 配置轮询打印 `[IME] config mode=en candidates=9 freq=on`（已保存配置回退默认值），Editor 词频提交失效。停机后离线检查 rootfs：`/data/ime.conf` inode 176 损坏（`bad type Mode 0000 Size 0`），`/data/ime/freq.txt` 未生成；inode 表块 27（inode 161–176）被 `/data` 目录块 2444 的内容覆盖，`e2fsck` 报 inode 被删除/目录项指向坏 inode。
- **根因**：64 位 ext2 共享算法 `ext2_ctx.block_buf` 是全盘唯一静态块缓冲。`syscall64_full.c do_chmod_path()` 在 `fs_open_sys.c` O_CREAT 之后无锁调用 `ext2_read_inode()` / `ext2_write_inode()`；`ext2_write_inode` 的“读 inode 表块 27 → 修改 → 写回块 27”期间，另一 CPU 的 `ext2_64_lookup`（如 `desk_shell` 轮询 `/data/ime.conf`）无锁把 `/data` 目录块 2444 读进同一 `block_buf`，随后写回块 27，把 inode 表覆盖成目录块内容。`ext2_64_list_dir`、`list_dir_entries_range`、`read_dir`、`read_contig` 等公共入口同样缺少事务锁。
- **修复**（`kernel/arch/x86_64/ext2_64.c`）：
  - 将 `ext2_read_inode`、`ext2_write_inode` 拆为 `_inner` + 外层 `fs_lock_enter/exit`；
  - 给 `ext2_64_lookup`、`ext2_64_list_dir`、`ext2_64_list_dir_entries_range`、`ext2_64_read_dir`、`ext2_64_read_contig` 加事务锁，利用 per-CPU 递归锁避免自死锁。
  - 第一次仅给 lookup/list 加锁仍复现 1/3（`bad=8 reset=1`）；再给 read_inode/write_inode 加锁后连续 4/4 次 `freq_probe` 全通过。
- **验证**：最终代码后 `freq_probe` 连续 4 次通过，`/data/ime.conf` 为 `mode=zh / candidates=7 / freq=on`，`/data/ime/freq.txt` 18 B（`你好 2`、`你们 1`）；提取 rootfs 执行 `e2fsck -fn` 输出 `HEPU_ROOT: 184/57344 files (0.0% non-contiguous), 7805/57344 blocks`，0 错误。证据 `smp-ext2-before-fix-repro.txt`、`smp-ext2-after-fix-4runs.txt`、`config-and-fsck.txt`。

## 8. QEMU 验证（1024×768，SMP2，全新默认镜像）

测试镜像 `/tmp/s3b5/s3b5.img`（SHA-256 `8a17201cb2db52fe7b3dd269b6920b9c5eedae092ed7e00c2280e920e00c1046`）；中文/IME 相关流程镜像由同一干净镜像首次启动后逐步生成。

| 场景 | 结果 | 证据 |
|---|---|---|
| 中文 OOBE 到中文桌面（新字体） | 中文语言步 → 北京 UTC+8 → Developer → 创建 `hepu` → 欢迎页 → 中文桌面；无 tofu/乱码 | `01..05-*.png`、`serial-oobe-zh-desktop.txt` |
| Settings Input 页三控件 | 切中文 `save=ok`、候选 7 `save=ok`、词频关 `save=ok`，每次 `desk_shell` 均打印对应 `[IME] config ...` | `06..08-*.png`、`serial-settings-input.txt` |
| Ctrl+Space 双向同步 | Settings 页按 `Ctrl+Space`：`[IME] mode=en` → `[SETTINGS-GUI] ime reload mode=en ...`；再按回 `mode=zh` 并同步；Settings 页不误入 IME | `09..10-*.png`、`serial-ime-editor.txt` |
| Editor 拼音、鼠标点选与翻页 | 输入 `nihao` 出现深色候选条 `1 你好 2 你好吗`；鼠标点候选 2 提交“你好吗”；`shi` 按 `0` 翻到 `2/10`；按 `1` 提交“时” | `11..15-*.png`、`serial-ime-editor.txt` |
| Terminal 中文命令与 UTF-8 退格 | `echo ` + `nihao` 候选提交“你好”；退格删整字；回车后 shell 输出“你”；`ush$ echo 你` 无乱码 | `16..20-*.png`、`serial-term-notes.txt` |
| Notes 中文与整字退格 | 输入提交“你好”“中文”并整字退格到“你好中” | `21..23-*.png`、`serial-term-notes.txt` |
| 锁屏揭示与解锁淡出 | 电源菜单 → 纸面锁屏 → 点击任意操作 → 登录页 → 输入口令解锁回桌面；串口 `reveal done (login ui)`、`fade mid (desktop 52% visible)`、`unlock fade done` | `24..28-*.png`、`serial-lock-anim.txt` |
| 词频 ON + 持久化 + fsck | Settings 开启词频 `save=ok`；Editor 提交 `你好/你们/你好` 后 `/data/ime/freq.txt` 为 `你好 2 / 你们 1`；`/data/ime.conf` 保持 `mode=zh / candidates=7 / freq=on`；`e2fsck -fn` 全 PASS | `serial-freq.txt`、`config-and-fsck.txt`、`smp-ext2-after-fix-4runs.txt` |
| `gate64.py --mode shell --smp 2` | PASS | `gate64-shell-smp2.txt` |
| `gate64.py --mode desktop --smp 2` | PASS | `gate64-desktop-smp2.txt` |
| 启动布局 | `[BOOT-LAYOUT] OK: constants consistent`；kernel=1,053,960/1,441,792 B（73.10%，margin=387,832） | `build-and-image.txt` |

- 构建：`make -C kernel/arch/x86_64 -j4`、`make -C user -j4`、`HEPU_IMG=/tmp/s3b5/s3b5.img HEPU_BUILD_DIR=/tmp/s3b5/build bash tools/make_single_img64.sh` 均成功；`python3 tools/check_boot_layout.py` OK。
- 证据目录：`docs/status/evidence-hpdesk-shell-s3b5-2026-12-27/`（28 张截图 + 6 份串口过滤 + 门禁日志 2 份 + `build-and-image.txt`、`font-info.txt`、`config-and-fsck.txt`、`smp-ext2-before-fix-repro.txt`、`smp-ext2-after-fix-4runs.txt`）。
- 展示图：`docs/assets/desktop-s3b5-settings-input-zh-2026-12-27.png`、`desktop-s3b5-editor-ime-bar-2026-12-27.png`、`desktop-s3b5-editor-candidate-click-2026-12-27.png`、`desktop-s3b5-terminal-echo-zh-2026-12-27.png`、`desktop-s3b5-notes-zh-2026-12-27.png`、`desktop-s3b5-lock-zh-2026-12-27.png`。
- 人工核对截图：Input 页中文/控件正常、候选条中文正常、终端/便签/编辑器正文与候选渲染无 tofu；锁屏为 hpdesk 纸面样式。

## 9. 边界与遗留

- 已完成：修饰键输入 ABI、ring3 拼音 IME（模式/候选/翻页/鼠标点选/词频/配置持久化）、Settings Input 页三行真实控件、Editor/Notes/Terminal/shell UTF-8 文本与退格、锁屏揭示/解锁淡出、`HepuCJK.ttf` 3813 字扩充、64 位 ext2 并发元数据损坏修复。
- 已知边界：
  1. IME 仅对内置 Editor/Notes/Terminal 等接入文本光标协议的目标生效；锁屏、OOBE、口令框明确不进入 IME；其他外部应用仍需在后续接入 `HDESK_EV_TEXT`/`HDESK_MSG_TEXT_CARET`。
  2. 锁屏揭示/解锁淡出各 320 ms，快于 screendump 延迟，截图仅捕捉到锁屏/登录/完成态，中间态由串口日志 `reveal done` / `fade mid (desktop 52% visible)` 证明。
  3. `lock_buf_surf` 用 `SYS_BRK` 分配不释放；新 CJK 字体使每个引用 `libhepuui` 的应用 BSS 约增 452 KB，未做低内存压力测试。
  4. Terminal shell 自身欢迎语与命令输出仍英文（程序输出不参与翻译）；Settings Input 页其余键盘/鼠标项与 Settings System 的 3 项仍缺 ring3 后端。
  5. 字体来源为新 `HepuCJK.ttf`（Droid Apache-2.0 + DejaVu 标点），生成脚本在 `tools/fonts/build_hepu_cjk.py`；尚未补独立字体 LICENSE/README 文件；后续新增界面中文仍需检查 cmap 覆盖。
  6. ext2 并发修复后的残留风险：`do_chmod_path` 等“先读 inode、后写 inode”的跨两次调用 RMW 仍非单事务，并发修改同一 inode 属性可能丢失一次更新（未观察到实际故障）；登记为 `OPEN-FS-INODE-ATTR-01`（P2）。`ext2_64_recount_free` / `ext2_64_repair_inode_dirs` 等离线维护入口未加事务锁，非运行时路径。
- 既有开放项保持：`OPEN-DESK-SKIN-01`、`OPEN-DESK-PARITY-01`、`OPEN-DESK-PID-01`、`OPEN-DESK-TINY-REFLOW-01`、`OPEN-DESK-S3A-BACKEND-01`、`OPEN-DESK-FILETIME-01`、`OPEN-DESK-TZ-01`、`OPEN-DESK-WHEEL-01`、`OPEN-D2-X11-01`、`OPEN-DEV-HUG3-01`；本轮新增 `OPEN-FS-INODE-ATTR-01`（P2）。
- 后续主线：S3b 切片 1–5 已完成，桌面迁移下一批按路线为 **S3c（显示缩放/分辨率/屏保/自定义色）→ S3d-2（USB/磁盘等系统工具）→ S3e（联网天气/桌面组件/系统工具套件）**；`OPEN-DESK-TZ-01` 等 P2 按需穿插，不阻塞 P1。