# P1-3 证据（2026-12-27）

对应状态文档：[HPDESK_P1_3_FILES_NOTES_CALC_2026-12-27.md](../HPDESK_P1_3_FILES_NOTES_CALC_2026-12-27.md)

## 截图

- `01-desktop-final.png`：最终源码镜像 1024×768 默认桌面。
- `02-files-root-list.png`：Files 根目录列表视图（复选框/名称/修改时间/大小）。
- `03-files-data-date-desc.png`：/data 按日期降序排序，`/data` 16 项夹具。
- `04-files-filter-al.png`：名称过滤 `al` 仅命中 `alpha.txt`。
- `05-files-data-grid-thumb.png`：网格视图 6 列，`gamma.png` 显示真实 PNG 缩略图。
- `06-files-grid-narrow-506.png`：Win+← 贴靠 506 宽后网格原生重排 4 列，缩略图缓存复用。
- `07-files-marked-menu.png`：标记 `big.bin` 后空白右键菜单。
- `08-files-paste-progress.png`：复制 `big.bin` 粘贴进度浮层与 CANCEL。
- `09-files-paste-done.png`：粘贴完成 17 项，新增 `big (copy).bin` 与 `PASTED 1 ITEM`。
- `10-files-delete-confirm.png`：DELETE MARKED 二次确认框。
- `11-files-delete-done.png`：删除完成 16 项，toast `MARKED ITEMS DELETED`。
- `12-files-paste-canceled.png`：大文件粘贴中途 CANCEL，回到 16 项并 toast `PASTE CANCELED`。
- `13-notes-legacy-loaded.png`：Notes 兼容读取旧 `/notes.txt`（32 B，LEGACY 提示）。
- `14-notes-ctrl-s-saved.png`：追加后 Ctrl+S 保存（37 B，Saved / [modified] 清除）。
- `15-notes-4096-loaded.png`：预置 4096 B / 128 行 `/data/notes.txt` 载入并显示末尾。
- `16-notes-buffer-full.png`：满 4096 插入被拒并显示 `BUFFER FULL`。
- `17-notes-pgup-scroll.png`：PgUp 回滚到前文行。
- `18-notes-f2-clear.png`：Notes 焦点下 F2 让键清空为 0/4096。
- `19-notes-exit-f2-topbar.png`：退出 Notes 后 F2 恢复切顶栏（顶栏 HIDDEN）。
- `20-calc-decimal-3.75.png`：Calculator `1.5 + 2.25 = 3.75`。
- `21-calc-negate.png`：`+-` 取反 `-3.75`。
- `22-calc-divzero.png`：`9 / 0` 显示 `Error`。
- `23-calc-overflow.png`：`999999999999 * 999999999999` 溢出 `Error`。
- `24-notes-saved-terminal-cat.png`：退出 Notes 后 Terminal `cat /data/notes.txt` 校验保存内容（早期构建同代码路径补拍）。

## 日志与脚本

- `serial-final-main.txt`：最终源码夹具 A 交互串口（Files 排序/过滤/粘贴/删除、Notes legacy 保存、Calculator 小数/取反/除零/恢复/溢出）。
- `serial-cancel-final.txt`：最终源码 Files 大文件粘贴 CANCEL 串口（`canceled=1 rc=-5`、`done=475136 total=3500000`）。
- `serial-notes-full-final.txt`：最终源码夹具 B 4096 B Notes 交互串口（Buffer full/PgUp/Ctrl+S 4096/F2 让键清空/退出后 F2 顶栏）。
- `gate-shell-smp2.log`：`gate64.py --mode shell --smp 2` PASS。
- `gate-desktop-smp2.log`：`gate64.py --mode desktop --smp 2` PASS。
- `build-user.log`：最终 `make -C user -j4` 0 warning 日志。
- `fixture-debugfs.cmd`、`fixture-write-notes-full.cmd`：夹具 A/B 文件注入命令摘要（夹具镜像由 `/tmp/hepu64_single.img` + debugfs 生成，仅验证用）。
