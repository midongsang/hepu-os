# K0：64 位用户态桌面协议与共享窗口表面

> **2026-12-28 校对注记**：本文是 2026-12-19 K0 初始协议记录；协议此后已扩展 `HDESK_MSG_CAPS`/`HDESK_CAP_RESIZE`/`HDESK_EV_RESIZE`、`HDESK_MSG_TEXT_CARET=9`/`HDESK_EV_TEXT=4`/`hdesk_poll_event_ex` 等（见 `user/libhepuui/include/hepu/desk.h`、`src/desk_client.c` 与 `docs/architecture/DESKTOP_INTERFACE.md`），当前消息/事件常量以源码为准。

状态：K0 实现完成，QEMU 实测通过（2026-12-19）。
日期：2026-12-19
关联：K1 / T4 Gate G4（`docs/status/K0_K1_USER_DESKTOP_2026-12-19.md`）

## 1. 目标与边界

K0 把“谁拥有屏幕、应用怎么画窗口”从内核桌面里拆出来：

- **compositor 独占 framebuffer**：用户态进程 `desk_compositor` 是唯一调用
  `SYS_FB_DESC / SYS_FB_ACQUIRE / SYS_FB_FLIP / SYS_FB_RELEASE` 并调用
  `SYS_INPUT_POLL` 的进程；它负责背景、窗口标题栏/边框/关闭按钮、鼠标指针与
  最终合成。
- **应用不碰 LFB 与输入端口**：应用只使用 `libhepuui`，通过 64 位 IPC 邮箱发
  控制消息，并在自己 attach 的共享内存窗口表面上绘制像素。
- **共享内存窗口表面**：内核新增 64 位 `SYS_SHM_CREATE / SYS_SHM_ATTACH`，把
  同一批物理页映射进 compositor 与应用两个地址空间（32bpp BGRX，stride = width）。
- **本期不做**：多窗口/叠放/拖拽缩放/焦点切换、输入法、剪贴板、双缓冲或按
  脏矩形局部合成；这些留给后续 K2+。

发布默认桌面仍是内核 `hpdesk`（完整壁纸/Dock/Settings/应用）。用户合成器是
ring3 桌面后端 `udesk` 的替代实现，测试时用 `DESK_DEFAULT=udesk` 构建内核选中
（见 §7）。

## 2. 内核 ABI（K0 新增）

| 号 | 名称 | 参数 | 返回 | 语义 |
|---|---|---|---|---|
| 254 | `SYS_SHM_CREATE` | `size`（字节） | 段 id（>0）；失败 `-1` | 当前用户进程成为 owner；最多 8 段，单段最多 512 页（2 MiB） |
| 255 | `SYS_SHM_ATTACH` | `id` | 用户虚拟地址；失败 `-1` | 把段物理页逐页映射进当前进程 MMAP arena，PTE 带写/用户/SHM 软件位 |

`SYS_MAX` 同步从 254 改为 256（254/255 是新增原生号；此前最高 `SYS_ACCEPT4=253`）。

### 2.1 `shm64` 生命周期

- 段表 8 槽，段内物理页由 `pmm64_alloc_page()` 分配并清零；
- 记录 owner 与 mapper 列表（最多 16 个 mapper）；owner 退出只清 owner 标记，
  最后一个 mapper 退出后释放物理页并打印 `[SHM64] release id=... pid=...`；
- 共享页 PTE 打软件位 `UA_SHM (bit10)`：
  - `vmm64_swap_out*` 跳过 SHM 页，避免把共享页换出后两进程状态不一致；
  - `uaspace_free_isolated` / `uaspace_fork_destroy` 跳过 SHM 页，不把别人仍在
    使用的物理页还给 PMM；
  - `uaspace_fork_copy` 遇到 SHM PTE 直接共享同一物理页，不深拷贝；
- 内核映射前用 `mm64_alloc_user_va()` 从现有低区 `0x64000000..` / 高区
  `0x70000000..` arena 分配未映射 VA，不改变 `sys_mmap` 主路径；
- `user_process_release` / `user_process_fork_release` 调用
  `shm64_release_pid()` 做退出回收。

### 2.2 K0/K1 实测暴露的两个 SMP 问题与修复

用户态桌面在 BSP 上由启动路径 `hepu_exec` 拉起，运行在 boot/idle 上下文里；
它 fork 出来的应用若绑在 BSP，idle 上下文不会进入 `process64_schedule()`，子进程
永远拿不到 CPU。修复：

1. `process64_enqueue_pid()`：仅当 `desk_udesk_exec_active()` 为真（用户态桌面
   `udesk64` 正在通过启动路径 `hepu_exec` 运行）、当前核是 idle 上下文
   （`process64_current_is_idle()`）且 AP 调度已就绪时，把该 fork 子进程绑到在线
   AP 并唤醒；普通进程 fork 仍按原有 SYS-06 语义绑父核。
   - 踩坑记录：最初只判断 idle+AP 就绪，结果 shell 里 `exec ipc_client.elf` 的
     fork 子进程也被改绑 AP；AP 上 fork 返回用户态路径崩溃（fresh boot 实测
     `FORKTRAMP cpu=0x1` 后 `#UD`/`#PF` panic）。因此用
     `desk_udesk_exec_active()` 限定范围，修复后 `tools/gate64.sh` 全 PASS，
     且用户态合成器/计算器复测正常。
2. `syscall64_init_for_cpu()`：每个 AP 的 `EFER` MSR 按 CPUID 能力补开 `NXE`。
   之前只有 BSP 在 kernel_main 补开；AP 上 PTE.NX 被硬件视为保留位，写入共享页
   会 `#PF error=0xF` 并触发无限 COW。AP 此时与 BSP 一致（`EFER=0xD01`）。

## 3. 桌面控制协议

复用 M67 的 64 位 IPC 邮箱（268B `ipc64_message_t`）：外层 `type` 与
`hdesk_wire_t.type` 相同，`length = sizeof(hdesk_wire_t) = 96`，载荷是定长
`hdesk_wire_t`（严格小于 256B 邮箱载荷）：

```c
typedef struct {
    uint32_t type;        /* HDESK_MSG_* */
    uint32_t win_id;      /* compositor 分配，当前固定 1 */
    int32_t  a, b, c, d, e;
    uint32_t width, height, stride, shm_id;
    char     title[48];
} hdesk_wire_t;           /* 96 bytes */
```

消息类型：

| 消息 | 方向 | 字段约定 |
|---|---|---|
| `CONNECT (1)` | app → compositor | `width,height,title` 请求窗口 |
| `WELCOME (2)` | compositor → app | `win_id, width,height,stride,shm_id`（surface 尺寸/句柄） |
| `COMMIT (3)` | app → compositor | 表面已更新；`a,b,c,d` 预留给脏矩形（当前全量合成，忽略） |
| `CLOSE (4)` | app → compositor | 主动关闭窗口，compositor 结束主循环并释放 FB |
| `EVENT (5)` | compositor → app | `a=kind(1 KEY/2 MOUSE), b=code(ASCII键码或0), c=x, d=y, e=buttons` |
| `PING/PONG (6/7)` | 双向 | 保留的健康检查，本期 UI 未使用 |

握手流程：

1. compositor 启动后 `SYS_IPC_QUEUE_CREATE`，把 PID 写入 `/desk.pid` 与
   `/data/desk.pid`（先 unlink 再创建；`/data` 不可用时按回退处理）；
2. compositor 在 `SYS_FB_ACQUIRE` **之前** `fork()` 出 launcher 子进程，子进程
   `execve(/desk_app 内容)` 拉起应用（避免继承 compositor 的 FB 映射）；
3. 应用 `hdesk_connect()`：创建自身 IPC 队列 → 轮询读 `/desk.pid`（或
   `/data/desk.pid`）→ 发送 `CONNECT(width,height,title)` → 非阻塞 `SYS_IPC_RECV`
   等 `WELCOME` → `SYS_SHM_ATTACH(shm_id)` 取得窗口表面 → 开始绘制；
4. 应用每次重绘后发 `COMMIT`；compositor 收到后置重绘标志并全量合成一帧；
5. compositor 独占输入轮询：把窗口本地坐标（`x-win.x, y-(win.y+28)`）的鼠标事件
   与键盘事件转发给应用；ESC 或标题栏关闭按钮会向应用发 ESC 事件，应用走
   `hdesk_close()` 退出，compositor 收到 `CLOSE` 后 `SYS_FB_RELEASE` 并退出；
6. compositor 退出时删除 `/desk.pid` / `/data/desk.pid`，串口打印
   `[COMPOSITOR] exit ticks=... frames=...`。

### 3.1 compositor 主循环

- 每轮处理全部待处理 IPC（CONNECT/COMMIT/CLOSE），再最多取 8 条输入事件；
- 鼠标 `force` 只在首次 poll 传 1（`sys_input64_poll` 会无条件造鼠标事件，
  每轮都传会导致持续无意义重绘）；
- `SYS_SLEEP(10)` 毫秒休眠，不做用户态忙等；
- 当前每帧全量绘制背景、信息卡、窗口（含标题栏/关闭按钮/阴影）、从共享表面
  逐像素 blit 应用内容、10×10 鼠标指针，再 `SYS_FB_FLIP`；
- 单窗口状态：`win_id/app_pid/shm_id/w/h/px/title`；`CONNECT` 时校验
  `80<=w<=800`、`60<=h<=600`、`w*h*4 <= 2 MiB`，失败回复失败/忽略；
- 窗口靠右放置（`x = fw - w - 60`，`y` 垂直居中），左侧留给协议说明卡。

## 4. `libhepuui`（K1 应用 SDK 起点）

目录 `user/libhepuui/`，构建产物 `user/build/libhepuui.a`：

- `include/hepu/desk.h`：上面协议类型/常量 + 客户端 API + `hui_surf_t` 绘制 API；
- `src/ui_draw.c`：5×7 位图字体（小写转大写、支持 `\n`），`hui_fill_rect` /
  `hui_draw_text` / `hui_draw_frame` / `hui_draw_text_center`，32bpp BGRX；
- `src/desk_client.c`：`hdesk_connect / hdesk_poll_event / hdesk_commit /
  hdesk_close` 以及基于表面指针的 `hdesk_fill_rect / hdesk_draw_text /
  hdesk_draw_frame / hdesk_hit`；IPC 队列满时重试发送；连接成功打印
  `[HEPUUI] CONNECTED pid=... win=... shm=... surface=WxH`；
- 连接等待/主循环使用原始 `SYS_SLEEP`（内核真实毫秒睡眠），不使用
  `ulib.h` 的用户态忙等 `sleep()`。

## 5. K1 应用

### 5.1 `hello-gui`（模板）

`user/apps/hello_gui/hello_gui.c`：420×280 窗口，标题 `HELLO-GUI`，显示
`HELLO HEPU UI`、`USERSPACE GUI ON LIBHEPUUI`、`IPC WINDOW + SHARED SURFACE`、
`CLICK ME` 按钮、`CLICKS: n`、`LAST KEY`、PID、`ESC / Q / TITLE X TO EXIT`。
鼠标点击按钮计数并打印 `[HELLO-GUI] CLICK count=... pid=...`；ESC/Q 退出并打印
`[HELLO-GUI] EXIT clicks=... ticks=...`。

### 5.2 `calculator_gui`（真实迁出示例）

`user/apps/calculator_gui/calculator_gui.c`：360×400 窗口，独立 PID 进程，不调用
`SYS_FB_* / SYS_INPUT_POLL`。4×4 按钮（`7 8 9 /`、`4 5 6 *`、`1 2 3 -`、
`0 C = +`），支持鼠标点按与键盘数字/运算符/Enter/`=`/`C`/Backspace/ESC/Q。
整数四则运算；除零显示红色 `ERROR` 并打印 `[CALC-GUI] ERROR divide by zero`；
表达式日志 `[CALC-GUI] EXPR a op b = c`；独立 `fmt_int` 处理负数显示（同时修了
`user/ulib.h` `itoa` 负数未取反导致负下标的问题）。

## 6. 关键源码索引

| 文件 | 作用 |
|---|---|
| `kernel/arch/x86_64/shm64.[ch]` | 64 位共享段创建/映射/退出回收 |
| `kernel/arch/x86_64/fs_mm_sys.c` | `mm64_alloc_user_va()` 从 mmap arena 分配未映射 VA |
| `kernel/arch/x86_64/vmm64.c` / `user_aspace64.c` | `PAGE_SHM`/`UA_SHM` 保护换出/销毁/fork 复制 |
| `kernel/arch/x86_64/syscall64_full.c` | `wrap_shm_create/wrap_shm_attach` 注册到 254/255 |
| `kernel/arch/x86_64/user_process.c` | 退出路径调用 `shm64_release_pid()` |
| `kernel/arch/x86_64/process64_full.c` | boot idle 桌面 fork 子进程改绑 AP |
| `kernel/arch/x86_64/syscall64_simple.c` | AP per-CPU 初始化补开 EFER.NXE |
| `user/libhepuui/include/hepu/desk.h` | 协议/绘制/客户端 ABI |
| `user/libhepuui/src/ui_draw.c` / `desk_client.c` | 绘制与 IPC/SHM 客户端实现 |
| `user/apps/desk_compositor/desk_compositor.c` | 用户态合成器 |
| `user/apps/hello_gui/hello_gui.c` | K1 GUI 模板 |
| `user/apps/calculator_gui/calculator_gui.c` | K1 用户态计算器 |
| `user/Makefile` | `libhepuui.a` 与三个 ELF 目标规则 |

## 7. 测试入口（可复现）

由于 BIOS 路径的 `tools/hepboot/write_config.py` 目前只写 LBA11 配置区，
BIOS 引导器未读取该配置；`hepu.desk=udesk` 在 UEFI 配置路径才生效。为了不让
测试改默认源码，内核 Makefile 提供编译期变量：

```bash
# 发布默认（hpdesk）
make -C kernel/arch/x86_64 -j4

# K0/K1 用户合成器验证内核（默认桌面后端改为 udesk）
make -C kernel/arch/x86_64 -j4 DESK_DEFAULT=udesk
make -C user -j4

# 镜像与 rootfs 注入
HEPU_IMG=/tmp/k1.img HEPU_BUILD_DIR=/tmp/k1build bash tools/make_single_img64.sh
# debugfs 写 /bin/udesk64.elf = desk_compositor.elf
#        /bin/calculator_gui.elf, /bin/hello-gui.elf
#        /desk_app = /bin/calculator_gui.elf 或 /bin/hello-gui.elf
```

完整命令、QEMU 参数、串口日志与截图见
`docs/status/K0_K1_USER_DESKTOP_2026-12-19.md` 与
`docs/status/k0-k1-evidence-2026-12-19/`。

## 8. 尚未完成 / 风险

- 单窗口、单应用；没有窗口管理器（多窗口、焦点、叠放、拖拽/缩放、关闭按钮
  以外的系统 UI）。
- 单缓冲共享表面：应用写表面与 compositor blit 之间没有 page-flip/双缓冲，
  没有显式同步；画面可能出现撕裂，但消息顺序 `COMMIT → 重绘` 保证提交通知
  能看到已写内容。
- compositor 全量合成，没有脏矩形；10ms 轮询 + 全屏 blit 是性能基线，K2 需
  改为按需重绘与局部提交。
- 共享段目前没有 `munmap/detach`/`shm_destroy` syscall：映射保留到进程退出，
  段表最多 8 段；同一个 pid 重复 attach 会取得多个 VA（同一段页）。
- BIOS 引导器未实现 LBA11 配置读取，`hepu.desk=udesk` 需走 UEFI 配置或
  `DESK_DEFAULT=udesk` 测试构建。
- K1 只迁移了 `calculator`（独立用户态 demo）和模板 `hello-gui`；完整桌面
  `hpdesk` 与其余内核应用（notepad/browser 等）仍在 K2+ 迁移路线，默认桌面
  仍为 hpdesk。