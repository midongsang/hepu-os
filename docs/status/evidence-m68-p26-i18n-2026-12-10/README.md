# M68 P2-6 多语言：任务管理器中文化

日期：2026-12-10
组件：`kernel/shared/desktop/hs_apps.c`

## 结论

任务管理器在 `zh_CN` 下标题、页签、按钮、表头、底部提示均已中文显示；`en_US` 下仍为英文。语言切换由 Settings → System → Language 触发行完成并持久化，重启后保持中文。

## 改动

- 新增 `m_zh()` 与 `m_tab_name()`。
- 标题 `任务管理`。
- 页签 `进程` / `设备`。
- 按钮 `结束任务`。
- 表头 `PID 名称 CPU MEM 优先级 核心 时间 状态`。
- 底部提示 `选中一个用户进程 · K+PID 仍可用`；结束确认/成功/失败提示同步中文。

## 证据

- `m68_taskmgr_i18n_en.png`：`en_US` 下 Processes / Devices / End Task 基线。
- `m68_taskmgr_i18n_zh2.png`：`zh_CN` 下 任务管理 / 进程 / 设备 / 结束任务，表头中文，PID 100 resident 行可见。
- `m68_taskmgr_v068_zh.png`：0.68.0 最终镜像复拍，系统摘要条显示 `Hepu OS v0.68.0`，避免证据里出现旧版本号。
- `m68_taskmgr_closed.png`：点击标题栏 X 后窗口关闭，Settings 露出；关闭区前置派发生效。

串口：`[L10N] language: zh_CN`，`[WM] create Task Manager 680x480`。

## 备注

线程统计行（`THREADS n ACTIVE ...`）仍为英文，属于调试信息，不影响本次界面级中文化验收。
