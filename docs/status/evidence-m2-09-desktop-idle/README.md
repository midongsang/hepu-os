# M2-09 桌面空闲/脏区性能收口证据（2026-12-17）

环境：QEMU 纯 TCG、2 vCPU、1024×768、1 GB、`-nic none`、`m2f1.img`（1024×768 非发布版镜像）。
启动 `/bin/dash -c /bin/true` 后停在桌面；锁屏证据用默认镜像，桌面证据临时在 rootfs 放 `/system.conf: lock=0`（取证后已删除）。
串口关键行：`[PERF]` 每 300 帧一行；`[PERF2]` 为本次新增的路径计数（见源码）。

## 1. 根因（当前 main 复现）

- 基线日志 `serial_before_fix_lock.txt`：静止锁屏仍是 `ratio=00000061`（0x61=**97%**）,
  `intervalK=0x1D7DA(≈120.8M)`、`renderK=0x1CD2C(≈118.1M)`、`presentK=0xAC08(≈44.0M)`。
  即每一帧都在走全量渲染 + 整屏 present；`present` 占单帧约 37%。
- 根因 1（主因）：`hs_tray_init()` 在进入锁屏前就创建了 Settings 浮动窗口，
  `hs_window_create_inner()` 给它写了 `anim_dur=12`；开机默认 `g_locked=1`，
  `hpdesk_render_inner()` 在锁屏分支提前 return，永远走不到 `hs_window_render_all()` 里
  清 `anim_dur` 的那段。`hs_anim_active()` 只看 `visible && anim_dur`，于是**锁屏/静态桌面
  永远 `animating=1`** → 跳帧、光标快路径、脏区局部路径全部进不去。
- 根因 2：`desktop64_run()` 每 500 轮无条件 `hpdesk_mark_dirty()`（"数据面板节拍"），
  即使锁屏或没有任何动态数值在屏上也一样；只修根因 1 后仍每 300 帧有 ~24 帧全量
  （`serial_after_anim_fix_only.txt`：`ratio=0x13`=19%，`full=24 skip=276`）。

## 2. 改动

1. `kernel/shared/desktop/hpdesk.c` `hs_anim_active()`：
   - 锁屏/登录态（`g_locked==1/2`）不统计窗口动画（此时窗口不渲染）；
   - 只统计 `visible && anim_dur && type!=PANEL && workspace==当前工作区` 且
     `g_frame_no - anim_start < anim_dur` 的窗口；过期 `anim_dur` 由查询顺手清零。
2. `hpdesk_render_inner()`：锁屏/登录时钟按分钟变化标一次脏（HH:MM 显示），
   替代过去每帧全量重绘来刷新时钟。
3. `hpdesk_periodic_refresh_needed()` + `desktop64_run()`：只有展开的灵动岛或可见的
   Task Manager 才触发 500 轮一次的数据面板标脏；锁屏/静态桌面不再被无条件全屏重绘。
4. `[PERF2]` 诊断行（每 300 帧）：`full/fd(脏标全量)/fa(动画全量)/dirty/cursor/skip` 计数，
   作为后续回归的结构指标。

## 3. 实测结果（同一 TCG 1024×768 环境）

| 场景 | 关键串口 | 结果 |
|---|---|---|
| 修复前 锁屏静止 | `serial_before_fix_lock.txt` | `ratio=0x61(97%)`；`full=300/300`（推论，PERF2 未加）；renderK≈118.1M，presentK≈44.0M |
| 只修动画锁存 | `serial_after_anim_fix_only.txt` | `ratio=0x13(19%)`，`full=24 dirty=0 cursor=0 skip=276` |
| 修复后 锁屏静止 | `serial_lock_static.txt` | `ratio=0x1(1%)`，`full=1 fd=1 fa=0 dirty=0 cursor=0 skip=299`；`intervalK=0xA5A5(42.4M)`，`renderK=0x1FB(0.51M)`，`presentK=0x82(0.13M)` |
| 修复后 桌面静止（Settings 窗口可见） | `serial_desktop_static.txt` | 稳态 `ratio=0x1(1%)`，`full=1 fd=1 fa=0 dirty=0 cursor=0 skip=299`；`intervalK=0xA6C6(42.7M)`，`renderK=0x251(0.59M)`，`presentK=0xA3(0.16M)`；`maxK` 约 0x3BF16 对应每 300 帧一次的兜底全量帧（`p99K≈0xA7A7`） |
| 拖动窗口 28 帧（临时打开 `hs_drag_selftest`，已还原开关） | `serial_drag_dirty_region.txt` | `[PROF0] partial_frames=29 full_frames=0`；`[SELFTEST] drag end, dirty_region_frames=29`；`last_dirty=608x652`（约 50% 屏），`presentK=23911K`（该 28 帧平均），未走整屏 present |
| 注入鼠标移动 30 次（HMP `mouse_move 6 3`） | `serial_cursor_only.txt` | `[P0] cursor-only fast path active (x=518 y=387)`；`cursor=22 skip=277 full=1 fd=1 fa=0`，期间 `ratio=0x2(2%)`；截图 `cursor_moved.png` 光标新位置周围无残影 |
| 截图 | `lock_static.png` / `desktop_static.png` / `cursor_moved.png` | 锁屏时钟/桌面窗口/光标正常 |

说明：`ratio=0x1` 是十六进制 1（1%），不是 10%；`renderK` 已包含 `presentK`。

## 4. 主机 QEMU CPU 采样（仅作参考，不是真机结论）

脚本每秒读 `/proc/<qemu-pid>/stat` 的 utime+stime 及线程统计，取启动后 50s 起的 43 个样本：
- 锁屏静止（fix1 内核）：QEMU 总主机 CPU avg **30.7%**（min 26 / max 42）。
- 桌面静止（fix2 内核）：总 avg **36.9%**；两个 vCPU 线程分别 avg 19.3% / 21.2%，IO 线程 3.7%。
- 桌面静止（最终内核）：总 avg **44.9%**（min 39 / max 54；采样时宿主机有其它负载，数值有波动）。

残余 CPU 主要来自 QEMU TCG 模拟 2 vCPU 的 1 kHz PIT/APIC 定时中断与每 tick 的轮询（TCG 模拟开销），
不是桌面重绘负载；**不能拿 TCG 主机 CPU% 当作真机/客户机 CPU%**，也不能据此宣称
ROADMAP 中「1080p 真机静止 <5% CPU」已验收。详见 `cpu_tcg_host_samples.txt`。

## 5. 边界 / 未完成

- 只测 1024×768 TCG；**1080p 与真机/KVM 的 CPU 基线未测**（M0 真机 10 次门禁仍 pending）。
- 300 帧（约 4.8s）兜底全量帧保留（防止漏标脏导致画面停更），所以静态下仍每 300 帧有一次全量，
  但平均 ratio 已从 97% 降到 1%。
- 拖动局部路径仍会调用 `hs_panel_render_all()` 全量重画面板（`[PROF5] panelK≈28.3M/帧`，是拖动帧最大头），
  后续可把面板也按脏区裁剪/缓存；本轮未改，避免扩大 M2-09 范围。
- 32 位内核可编译（`make` 通过），但 32 位 QEMU 桌面性能未复测。
- `m2f1.img` 为临时取证镜像（`lock=0`、`sdlinput_cmd=/bin/dash -c /bin/true`）；普通镜像由 `mkimg.sh` 重建即可。
