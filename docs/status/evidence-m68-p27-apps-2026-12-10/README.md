# M68 P2-7 占位应用落地证据（2026-12-10）

## 范围
- Calculator、Notes、About 三个占位窗口落地为真实应用；Browser 仍保留占位，不纳入 P2-7 本轮范围。

## Calculator
- 真实窗口 340×440，按钮 5×4，固定两位小数整数运算（long long 分）。
- 点击 `1 + 2 =` 显示 `3`：`m68_calc_3.png`；启动态 `m68_calc_boot.png`。
- 支持键盘数字、`+-*/`、Enter/=、Esc/C、Backspace。

## Notes
- 真实窗口 560×460，UTF-8 缓冲区，默认路径 `/notes.txt`。
- 支持 Ctrl+S 保存、F2 清空、方向键、回车、退格、IME UTF-8 插入；本轮新增底部 `Save` / `Clear` 可点击按钮。
- **真实 bug 1**：`ext2_64_write_file()` 成功时返回写入字节数，不是 `0`；初版保存判断 `rc == 0` 永远落入 `Save failed`。修复为 `rc == notes_len`。
- **真实 bug 2（启动层）**：M68 新桌面代码使 64 位内核达 1,377,528 B，超过 stage2 的 42×32KB=1,312.5KiB 加载槽，尾部被截断后 QEMU 在长模式入口反复重启。修复：64 位内核起始 LBA 2000→1800，stage2 块数 42→44（1.375MiB），上界 LBA4616，距 32 位内核 LBA4700 仍有 84 扇区；`make_single_img64.sh` 同步 `KERNEL64_LBA=1800`。
- 验证：点击 `Save` 后状态栏 `Saved /notes.txt`，串口 `[NOTES] saved /notes.txt len=147 create=0`（`m68_notes_saved_ok.png`）。
- 重启后 Notes 自动载入同一内容，证明落盘持久化（`m68_notes_reloaded.png`）。
- 主机侧 `debugfs -R "cat /notes.txt"` 读回：

```
HepuOS Notes

Ctrl+S  Save to /notes.txt
F2      Clear buffer
Arrows  Move cursor

This buffer survives reboot after Save.
m68 save tm68savem68save
```

## About
- 真实窗口 620×440，显示 Hepu OS、Version 0.65.1、64-bit SMP kernel / HepuShell desktop、CPU cores、Memory、Display、Uptime；`m68_simple_apps.png`。
- 实验性系统说明已保留，不冒充生产系统。

## 结论
Calculator/Notes/About 不再是 `App content rebuilding (V0.55.0)` 占位；Calculator 点击运算、Notes 编辑+保存+重启回读、About 系统信息均有 64 位 QEMU 截图与串口/主机读回证据。
