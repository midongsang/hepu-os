# M68 P2-5 设置证据（2026-12-10）

## 修复
- 真实 bug：`hpdesk_handle_pending_app()` 的同名窗口循环只在 `!visible || minimized` 时恢复并返回；Settings 已可见时循环结束后继续落到新建分支，Dock 每点一次 Settings 就多开一个窗口。
- 新建 Settings 后又没有 focus/raise，点击落在下层 Files，左侧导航点不动。
- 修复：同名窗口无论是否可见/最小化，恢复后统一 `hs_window_focus(e); return;`；新建 Settings 后 `hs_window_focus(w)`。

## 取证
1. 修复后重启，串口只有一次 `[WM] create Settings 600x560`，Settings 单实例并正确前置（`m68_settings_fixed.png`）。
2. 左侧导航真实几何 x676–796；点击 `700,370` 切到 System 页，串口 `[SETTINGS] nav page=0x2`；页面显示 OS/Kernel/CPU/Memory/Graphics/Filesystem、Language、Drivers、Notify Pos、Storage、Registry、Associations（`m68_settings_system5.png`）。
3. 点击语言行 `930,492`，设置与桌面整体切中文，串口 `[SETTINGS] language switched (independent row hit)`；重启后仍中文，证明 `reg64_save()` 持久化生效（`m68_lang_switch.png`）。

## 结论
设置单实例、置顶、导航命中、System 页、语言切换与持久化均已在 64 位 QEMU 桌面验证。
