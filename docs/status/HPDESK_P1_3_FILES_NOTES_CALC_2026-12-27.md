---
title: P1-3 Files 基础增强、Notes 与 Calculator 对齐
status: active
sys_version: 0.69.1
updated: 2026-12-27
owner: desktop
source_of_truth: user/apps/k2apps/files_gui.c
---

# P1-3：Files 基础增强、Notes 与 Calculator

> 范围：`OPEN-DESK-APPS-02` 的 P1 第三片——Files 排序/过滤/多选/网格 PNG 缩略图/复制删除进度与取消；Notes 光标/滚动/保存/清空/4096 B 与旧路径兼容；Calculator 20 键/分定点小数/退格/正负号。
> 结论：**P1-3 三份应用实现并验证完成**，`gate64 shell/desktop --smp 2` 双 PASS，未改内核。保留边界（Files 高级 P2、4 MB/深度/条目上限、Notes 鼠标点字定位未做等）见 §7，不写成与 hpdesk 全量等价。

## 1. 改动文件

| 文件 | 改动 |
|---|---|
| `user/apps/k2apps/files_gui.c` | 2746 行重写：列表（NAME/MODIFIED/SIZE + 复选框）/网格（108×82，六列宽屏/四列窄屏原生重排）双视图；NAME/MODIFIED/SIZE 排序升降序；名称过滤；多选 marks 与 `COPY MARKED`/`DELETE MARKED`/`CLEAR`；PNG 缩略图缓存（最多 12 槽，首帧占位、提交后按 pending 异步解码、`load_dir` 按完整路径复用）；复制/删除进度浮层 + CANCEL；保留 ROOT/DATA/BIN/REFRESH、空白与行右键菜单、新建文件/文件夹、复制/粘贴/重命名/删除确认/属性 chmod/文本查看器/在 Editor 打开 |
| `user/apps/k2apps/notes_gui.c` | 550 行重写：4096 B 文本、优先读 `/data/notes.txt`、缺失时兼容读旧 `/notes.txt` 并提示 `LEGACY`；UTF-8 光标（左右/Home/End/上下逻辑行）、Backspace/Delete、PgUp/PgDn 与光标跟随滚动；`/data/notes.txt` 保存、Ctrl+S/F5/SAVE、CLEAR/F2（焦点让键）、ESC 保存退出、4096 满拒绝并重绘状态栏 |
| `user/apps/calculator_gui/calculator_gui.c` | 502 行重写：5×4 20 键（`.`/`<` 退格/`+-` 正负号）、分定点 `long long` 两位小数、除零与乘/表达式溢出 `Error`、错误后清空恢复、键盘输入与鼠标布局 |
| `user/apps/desk_shell/desk_shell.c` | `work_bottom()` 在任务条因 Dock 抬升时取 `min(fh-TASKBAR_H-20, taskbar_sy-6)`，避免层叠窗口底部被任务条/Dock 遮挡；F2 在 NOTES 焦点时让键给便签清空，其余窗口仍切顶栏 |
| `user/ulib.h` | 新增 `utoa64_ulib()`；内联 `printf` 解析 `l/ll`，`%d/%u/%x/%o` 支持 `%ld/%lld` 等 64 位参数；修复 Calculator `%lld` 在读取 `%s` 时错位崩溃 |

未改内核；`user/libhepu/stdio.c` 保持原样。

## 2. Files 基础增强

- **视图/排序/过滤**：LIST↔GRID 切换；SORT 在 NAME/MODIFIED/SIZE 间循环；ASC↔DESC 切换；过滤框实时按子串过滤并以 `ESC` 清空；底栏显示过滤命中与 marks/clipboard 状态。
- **多选 marks**：列表与网格左侧复选框可多选，支持 `COPY MARKED`、`DELETE MARKED`（二次确认）与 `CLEAR`；无 marks 时沿用单文件右键复制/粘贴/删除。
- **网格 + PNG 缩略图**：PNG 解码为 48×36 缩略，最多缓存 12 项；网格宽屏 6 列、贴靠 506 宽时四列重排；`gamma.png` 实测显示真实缩略图，缓存项切回列表再进网格复用。
- **复制/删除进度与取消**：3.5 MB `big.bin` 粘贴进度从 0% 到完成，CANCEL 中止并清理部分目标（`rc=-5`）；完成生成 `big (copy).bin`；删除 `DELETE MARKED` 带确认与 `MARKED ITEMS DELETED` 提示。进度期间保留取消键轮询与有限节流（每 16 次 pump 重绘一次）。
- **保留能力**：ROOT/DATA/BIN、REFRESH、空白右键与行右键、NEW FILE/NEW FOLDER/COPY/PASTE/RENAME/DELETE/PROPERTIES、查看器、Editor 打开、属性 chmod；路径/文件数上限沿用 `MAX_ENT=48`、单文件复制 4 MB、递归复制深度 4/128 项、删除深度 8。

## 3. Notes 对齐

- **读写兼容**：启动优先 `/data/notes.txt`；旧 `/notes.txt` 存在且新文件缺失时读取旧文件，顶栏提示 `LEGACY /notes.txt -> /data/notes.txt`，保存/退出统一写 `/data/notes.txt`（不删除旧文件）。
- **编辑/光标/滚动**：UTF-8 安全删除，左右按字符移动、上下逻辑行保持列、Home/End、Backspace/Delete；PgUp/PgDn 滚动并保证光标行可见；`BYTES n/4096` 状态、`[modified]` 脏标记。
- **保存/清空/退出**：Ctrl+S、F5、SAVE 均写盘并提示 `Saved /data/notes.txt`；CLEAR 与 F2（Notes 焦点让键）清空并置脏；ESC 保存后退出；`/data/notes.txt` 满 4096 时拒绝插入并显示 `Buffer full (4096 B max)`。
- **实测**：旧 `/notes.txt` 32 B 载入并提示 LEGACY，追加 Ctrl+S 后保存 37 B，退出后 Terminal `cat /data/notes.txt` 可读；4096 B（128 行）夹具载入停在末尾，输入被拒，PgUp 回滚，Ctrl+S 保存 4096 B，F2 清空为 0/4096 且顶栏保持显示。

## 4. Calculator 对齐

- **键位**：5×4 20 键（7 8 9 /；4 5 6 *；1 2 3 -；0 . = +；C < +-），窗口 360×460。
- **定点运算**：金额以分为单位的 `long long`；`1.5 + 2.25 =` 输出 `3.75`；`+-` 得 `-3.75`；`<` 在结果态复位为 0 与 hpdesk 基线一致；除零/乘法溢出显示 `Error` 并可继续输入恢复（`2+3=5`）；键盘 `12/4`+Enter 输出 `3`。
- **崩溃根因与修复**：点击 `1 . 5 +` 后 `press_op -> printf("%lld", ...)` 触发用户态 #PF（`rip=0x40000CC2`）；`user/ulib.h` 内联 printf 不识别 `l/ll` 长度修饰，读取 `%s` 指针错位。已在 `ulib.h` 增加 64 位整数格式化并解析 `l/ll`，全量 `make -C user` 0 warning。

## 5. 本轮定位并修复的桌面/应用问题

1. **`ulib.h` printf `%lld` 崩溃**：影响所有引用 `user/ulib.h` 的应用；补 `utoa64_ulib()` 与 `l/ll` 解析，未修改 `libhepu/stdio.c`。
2. **层叠窗口被抬升任务条/Dock 覆盖**：100% 逻辑高度 ≥700 时任务条抬到 y=630，原 `work_bottom()` 仍按 `fh-54` 留窗，导致第三个窗口底边盖住 Calculator 底排/Notes 页脚；修正后窗口底边止于任务条上方 6px（Notes 页脚、Calculator 底排可见）。
3. **Files 粘贴进度 done 翻倍**：`copy_one_file()` 已累计 `g_prog_done += n`，`paste_clipboard()` 又加 `(int)sz`，3.5 MB 显示 `7000000/7000000`；删除重复行后为 `done=3500000 total=3500000`。
4. **网格缩略图首帧阻塞/空白窗**：改为首帧先画 `PNG` 占位，主循环首帧提交后逐张解码 pending 再重绘；`load_dir()` 不再清空缩略缓存，改按完整路径复用。
5. **Notes 满缓冲提示不刷新**：`notes_insert_bytes()` 拒绝插入时未置 `g_need_draw`，状态栏仍显示旧文案；补 `g_need_draw=1` 后实测显示 `BUFFER FULL`。
6. **F2 清空被顶栏全局键吞掉**：`desk_shell` 在 NOTES 焦点时把 `0xA1` 让给 Notes（与 Editor F5/F6 让键同模式）；退出 Notes 后 F2 仍切顶栏（日志 `hotkey F2 panel=top_bar`）。

## 6. 验证与证据

- **构建**：`make -C user -j4` rc=0、0 warning（最终源）；`bash tools/make_single_img64.sh` rc=0；未改内核。
- **门禁**：最终 `/tmp/hepu64_single.img` 上 `python3 tools/regress/gate64.py --mode shell --smp 2` 与 `--mode desktop --smp 2` 均 PASS。
- **QEMU 1024×768 SMP2 夹具 A**（`/notes.txt` 32 B、`/data` 含 alpha/beta/gamma.png/3.5 MB big.bin/testdir 等）：
  - Files：/data 列表排序/过滤 `al`→1 项；网格 gamma.png 真实缩略图；贴靠 506 宽四列重排；mark big.bin→COPY MARKED→PASTE，`progress begin title=PASTE total=3500000`、`paste count=1 ok=1 canceled=0`、`progress end title=PASTE done=3500000 total=3500000`，列表 17 项并出现 `big (copy).bin`；另轮 PASTE 约 0.9s 点 CANCEL：`canceled=1 rc=-5`、`done=475136 total=3500000`，列表回到 16 项且 toast `PASTE CANCELED`；mark big.bin→DELETE MARKED→确认：`delete-marked n=1 ok=1 canceled=0`，列表 16 项且残留 `big (copy).bin`，toast `MARKED ITEMS DELETED`。
  - Notes：旧 `/notes.txt` 载入（32 B LEGACY）；输入 Ctrl+S→`saved ... bytes=37 legacy_read=0`；退出后 Terminal `cat /data/notes.txt` 内容正确。
  - Calculator：`1.5+2.25=3.75`、`+-`→`-3.75`、`9/0`→`Error`、`2+3=5`、`999999999999*999999999999`→`ERROR overflow`、键盘 `12/4`+Enter→`3`，无 #PF。
- **夹具 B**（`/data/notes.txt` 预置 4096 B 128 行）：Notes 载入 `BYTES 4096/4096` 显示末尾行；输入 `x` 拒绝并显示 `BUFFER FULL`；PgUp 回滚至 90 行附近；Ctrl+S 保存 4096 B；F2 日志 `hotkey F2 yield to NOTES win=1`、`clear (buffer emptied, unsaved)`，显示 `BYTES 0/4096 Cleared - save to keep [modified]` 且顶栏仍在；ESC 保存退出后 F2 恢复切顶栏 `mode=2(HIDDEN)`/`mode=0(FULL)`。
- **稳定性**：最终交互串口 3 份与最终门禁/取消串口均 0 `PANIC/EXCEPTION/STACK SMASH`。
- **证据**：`docs/status/evidence-hpdesk-p1-3-2026-12-27/`（24 张截图 + 3 份串口 + 双门禁/构建日志 + 夹具命令）；展示图 `docs/assets/desktop-p1-3-files-grid-2026-12-27.png`、`desktop-p1-3-files-paste-2026-12-27.png`、`desktop-p1-3-calculator-2026-12-27.png`、`desktop-p1-3-notes-2026-12-27.png`。

## 7. 边界与下一步

- 保留：Files 多标签、树侧栏、快捷目录、递归搜索、拖拽移动、JPEG 缩略图归 P2；单文件 4 MB、递归深度 4/128 项、删除深度 8、`MAX_ENT=48` 上限未扩；Notes 不支持鼠标点正文定位光标（键盘光标/滚动已对齐）；F2 清空仅在 Notes 焦点让键，其余场景 F2 仍切顶栏。
- 下一步：**P1-4 Tasks 数据补齐**（内核任务快照补每进程 CPU/MEM 与系统 CPU/MEM/RX/TX 采样，Tasks 列显示并按 CPU 降序），随后 P2 Files 高级/Tasks 曲线与 Devices/JPEG 壁纸。
