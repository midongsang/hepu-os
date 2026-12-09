# M68 P2-4 文件管理器证据（2026-12-10）

## 修复
- 真实 bug：桌面级 F9 平铺快捷键在应用按键之前消费，导致 Files 的 F9 Paste 永远收不到；按 F9 只会把窗口左右平铺。
- 修复：在 F9 全局处理前取焦点窗口，焦点标题为 `Files` 时跳过全局平铺，让 F9 落到 `hs_apps_handle_key()` / `f_handle_key()`。
- 位置：`kernel/shared/desktop/hpdesk.c` 的 `hpdesk_handle_key()` `key == 0x43` 分支。

## 取证
1. Files 打开 `/`，选中 `c64.txt`，F6 复制；底部状态 `Copied 1 item(s)`（`m68_files_copied.png`）。
2. 点击快速位置 `usr` 进入 `/usr`，按 F9；列表出现 `c64.txt`，状态 `Copied 1 item`，窗口保持普通浮层未平铺（`m68_f9_paste.png`）。
3. F3 属性浮层：Name `bin` / Type `Folder` / Size `4K` / Path `/bin`（`m68_files_props.png`）。

## 结论
F9 粘贴路径已在 64 位 QEMU 桌面真实执行，不是静态代码推断。属性/复制/粘贴均可用。
