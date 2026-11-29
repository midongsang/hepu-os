# 32 位桌面对齐 M6 证据（2026-11-30）

## 结论

32 位桌面核心闭环在 QEMU 合成环境中成立：

- Settings 导航可真实点击，System 页语言行可在中文/英文之间切换并即时重绘。
- Input 页真实显示并读写 IME 状态：`中文（ZH） / 每页候选 9（或 7） / 记住词频 开（或 关）`。
- `ime.conf` 四键（`sys.lang`、`sys.ime_mode`、`sys.ime_candidates`、`sys.ime_freq`）读写和二次启动保留成立。
- 终端 F12 打开后，F9 切英文输入命令前缀，再切中文输入 `nihao`，候选 `ni hao` 可选“你好”，执行 `echo 你好` 输出“你好”。
- 64 位在共享改动后可启动、锁屏、用测试账户 `hepu123` 解锁进入桌面，Settings 正常渲染。

## 本段修复

1. `kernel/kunit/kunit_event_log.c`、`kunit_system_manager.c`、`kernel/shared/log/event_log.c` 的 256 条事件数组改为 `static`。`event_log_entry_t` 单条 184B，256 条约 47KB，32 位 16KB 主栈无法容纳；KUnit 在桌面首帧后运行，栈下探覆盖 BSS 中 `g_ime_mode`，使其变成 ASCII `"wrap"`。
2. `kernel/sched/shell.c` 的 `HEPU_BOOT_DEBUG` 自动测试块加 `static int autotest_ran` 一次性闸门，避免 `sys_exit` 重入 `shell_main()` 时无限重跑 auto-test。
3. 清理全部临时探针（`[IMEDBG]`、`[IMEINIT]`、`[IMESET]`、`[IMEPG]`、`[S1K]`、`[M32RAW]`、`[M32PKT]`、`[E2R]`、`[E2W]`、`ime_probe32()` 等），保留功能性日志。

## 证据

| 文件 | 内容 |
| --- | --- |
| `00-settings-system-zh.png` | System 页中文，语言行“中文 [切换]” |
| `01-settings-system-en.png` | 点击语言行后整页切英文，语言行“English [switch]” |
| `02-settings-system-zh-back.png` | 再点一次切回中文 |
| `03-settings-input-zh.png` | Input 页“中文（ZH）/ 每页候选 9 / 记住词频 开” |
| `04-persist-boot1-input.png` | 第一次启动改为“7 / 关” |
| `05-persist-boot2-input.png` | 同一磁盘第二次启动仍为“7 / 关” |
| `06-terminal-candidates.png` | 终端候选 `ni hao`，`1.你好` |
| `07-terminal-echo-zh.png` | 提交后执行 `echo 你好`，输出“你好” |
| `08-64-login.png` | 64 位登录页 |
| `09-64-desktop.png` | 64 位解锁后桌面与 Settings |

## 复现要点（QEMU 合成环境）

- 32 位：双内核镜像启动菜单按 `2`。
- 64 位：启动菜单按 `1`；测试账户由 `/account.conf` 注入，口令 `hepu123`（仅回归夹具）。
- 32 位 Settings 导航点击命中区与视觉有约 50px 水平偏移：Input 行点击用 `(800,450)`；System 行用 `(800,300)`；System 页语言行用 `(900,414)`。
- 鼠标移动必须分段发送相对位移；单次大位移会丢包。到 `(800,450)` 的有效序列为 `+160,+100` 三次，再 `+160,+50`。

## 边界与未闭合项

- 所有截图均来自 QEMU 合成环境，不代表真机已验证。
- 32 位 System 页仍显示内存 0 MB、CPU 1 核、驱动 0；属信息采集缺口，不影响本次点击/IME 闭环。
- `Ctrl+Space` 真实组合键仍未在 HMP 下验证成功；当前以 F9 作为可用输入法切换键，Settings 文案仍写 `Ctrl+Space`。
- 32 位桌面串口每帧出现 `[HPD32-POOL] full`，说明桌面绘制池已耗尽；本次页面切换与输入仍可用，但长期绘制资源回收未收口。
- P3 `/data` 真实分区、只读盘/无 `/data` 降级未完成。
- 64 位本次只验证到解锁进桌面和 Settings 渲染；64 位 Input 页点击与 IME 候选未在本段重新取证。
