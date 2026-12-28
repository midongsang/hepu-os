<div align="center">

<h1>赫普OS</h1>

<p><strong>从固件开始写的 32/64 位 x86 操作系统</strong><br>
不基于 Linux · UEFI/Legacy 引导 · ext2 · 双栈 TCP/IP · Linux ABI 兼容层 · Xorg + Mesa GLX</p>

<p><a href="docs/assets/hepu-demo-0.69.3-2026-12-19.gif" title="点击查看 8 秒 GIF"><img src="docs/assets/hepu-demo-0.69.3-2026-12-19.gif" width="760" alt="赫普OS 64 位桌面演示"></a></p>

<p><sub>开发主线 0.69.3 候选界面 · 1024×768 · QEMU 截屏关键帧：锁屏 → 登录 → 桌面 → 侧栏 → 终端 → 设置 → 任务管理器（8 秒 GIF，900×675）</sub></p>

<p>
<a href="docs/status/VERSIONING.md"><img src="https://img.shields.io/badge/release-v0.69.1-2ea44f" alt="Release"></a>
<a href="docs/status/ANDROID_LIMBO_0_69_3_2026-12-13.md"><img src="https://img.shields.io/badge/candidate-v0.69.3-blue" alt="Candidate"></a>
<a href="LICENSE"><img src="https://img.shields.io/badge/license-GPL--3.0-blue" alt="License"></a>
<a href="#当前状态"><img src="https://img.shields.io/badge/tested-QEMU-2ea44f" alt="QEMU"></a>
</p>

<p>
<a href="#先看桌面">先看桌面</a>&nbsp;·&nbsp;
<a href="#从源码构建">从源码构建</a>&nbsp;·&nbsp;
<a href="#界面">界面</a>&nbsp;·&nbsp;
<a href="#当前状态">当前状态</a>&nbsp;·&nbsp;
<a href="#文档">文档</a>
</p>

</div>

赫普OS 是一个从引导器、内核、图形桌面、ext2 文件系统到 TCP/IP 协议栈都自研的
32/64 位 x86 操作系统，不基于 Linux。64 位主线现已打通 Linux 用户态兼容层、
fbdev/SDL 1.2、真 Xorg + Mesa 软件 GLX、IPv4/IPv6 双栈网络与 DNS 抗投毒基线；
32 位保留并行内核与 ring3 窗口合成器。

## 先看桌面

三条命令，不编译：

```bash
# 1. 下载仓库和最新 UEFI 镜像
git clone https://github.com/midongsang/hepu-os.git && cd hepu-os && curl -L -o hepu64_uefi.img https://github.com/midongsang/hepu-os/releases/latest/download/hepu64_uefi.img

# 2. 启动到桌面
bash tools/demo.sh --img hepu64_uefi.img

# 3. 启动自检：能拍到锁屏，说明 GUI 已经起来
bash tools/demo.sh --img hepu64_uefi.img --shot 75
```

需要 `qemu-system-x86` 和 `ovmf`；缺依赖时脚本会打印安装命令。没有 OVMF 时：
`bash tools/demo.sh --img hepu64_single.img --legacy`。

- **从固件到桌面。** 引导后进入 64 位 ring3 用户态桌面 `desk_shell`（`/bin/udesk64.elf`）；
  桌面失败或退出自动落到 80×25 帧缓冲文本控制台与内核 shell。
- **不是只跑个壳。** 已经跑通过真实 SDL 1.2 游戏 sopwith 1.8.4、真 Xorg + Mesa GLX
  `glxgears`（34.6–37.8 FPS）、系统内 TCC 自举、32 位 `steamcmd` 自更新下载，以及
  真实 QEMU e1000 上的 IPv6/DNS 投毒门禁；每一步都有串口日志或截屏证据。
- **不把“源码存在”当“可用”。** 验收口径是真实 QEMU/真机运行结果；宿主只用于编译和对照。

## 现在能做什么

- **桌面与会话（64 位 ring3 `desk_shell`，hpdesk 外观迁入 S2d，窗口管理/工作区 S2e，应用与交互修复 S2f，真实 resize/reflow S2g，控制中心/通知/实时状态/电源 S3a，内置应用基础 Tasks/Files/Editor/About S3d-1）**：默认桌面为 `/bin/udesk64.elf`，
  已迁入 hpdesk 0.69.3 外观基线：渐变壁纸、全宽半透明胶囊顶栏 + 居中时钟岛 + 4 枚位图状态图标、
  48 px DejaVu TTF 大时钟与 20 px 日期、可收起左侧 `APPS` / `WEATHER` 侧栏（280×500 面板，3 列
  80×88 图标格，4 行×3 列可视 + 右侧滚动条，收起状态持久化 `/data/k2_sidebar_open`；hpdesk 同源 32 px 图标位图与 10 px 换行标签：Terminal、Files、Tasks、Settings、
  Notes、Calculator，以及最多 16 个已安装 HUG3 外部应用）、Xcursor 光标、离线天气卡与浅暖圆角窗口；
  窗口最多 16 个（第 17 个明确拒绝 `window table full`，16 窗任务条 chip 自动压缩单行），统一 compositor 浅暖圆角标题栏（含 18 px 应用图标 + TTF 标题，内置应用不再画重复顶栏），
  支持拖拽、最小化、最大化/还原、任务条恢复与关闭，有窗口时才显示底部任务条；**S2e 窗口管理**：边缘缩放、
  标题栏拖拽贴靠（左/右半屏、顶边最大化预览与还原）、`F9` 当前工作区网格平铺、`F10` 焦点左右贴靠、`F11` 基础全屏、
  `F1`/Tab 任务切换器、4 个真实工作区（底部胶囊点击/数字键 1..4、`F6`/`F7` 切换、`F8` 把焦点窗口移到下一工作区并跟随，任务条只列当前工作区）、
  桌面右键菜单（REFRESH / OPEN FILES / DISPLAY / TASKS）与标题栏/桌面空白右键菜单（窗口 CLOSE / CANCEL，应用内容区右键转发给应用），贴边自动翻转、24px 容错热区 + 180ms 悬停延迟关闭；
  单层菜单不引入多级复杂度，预测锥留待未来子菜单出现时实现；**S2f**：6 个内置系统应用单实例（重复点击只聚焦原窗口、不再多开）；
  Files 显示 `NAME / MODIFIED / SIZE` 日期列，行右键弹出 `PROPERTIES / CANCEL`，属性浮层显示文件类型、大小、MODIFIED/CHANGED、创建时间（EXT2 无 birth time 时如实 `N/A`）、建议打开方式、权限三位八进制与 OWNER/GROUP/OTHER 的 R/W/X 开关，`APPLY` 走 `SYS_CHMOD` 修改权限；**S2g**：新增向后兼容 `HDESK_MSG_CAPS`/`HDESK_CAP_RESIZE` 与 `HDESK_EV_RESIZE` 协议，desk_shell 为窗口分配整屏上限 SHM 表面（固定 `surf_stride`），在 F9 平铺/贴靠/最大化/全屏/还原时通知内置 6 应用按新尺寸原生重排，不再拉伸整窗位图（Files/Calculator/Terminal/Notes/Tasks/Settings 均已适配；未声明能力的旧/外部应用保留盒式滤波缩放回退；极小车窗/拖拽实时/外部适配边界见 `OPEN-DESK-TINY-REFLOW-01`）；`shm64.c` 单段上限 2→4 MiB 并修复段槽复用失败清理风险；
  **S3d-1 内置应用基础**：新增 `SYS_TASK_SNAPSHOT(263)`/`SYS_TASK_KILL(264)`（快照任意 ring3 只读、结束任务仅 `/bin/tasks_gui.elf` 且保护 udesk64/自身）；修复 kill 清理 double-free 与同核非当前进程直接 release 导致旧 PCB 恢复串槽（Tasks 结束后启动 About 触发 PANIC-00/0E），现统一异步 `kill_requested` 由目标用户态 IRQ 释放；PS/2 F1–F10 改 `0xA0..0xA9` 消除大写 A/B 与 F7/F8 冲突。侧栏 8 应用（新增 Editor/About）；Files 新建/复制/粘贴/重命名/删除二次确认/只读查看器/用 Editor 打开/属性+chmod；Editor 独立 GUI（打开/保存/退出/热加载）；Tasks 行选择/END TASK 二次确认/保护提示/结束 Calculator，`desk_shell` 自动清理被杀应用窗口；About 660×452 独立窗口与 Settings About 动态 7 行；F7/F6 工作区切换。QEMU 1024×768 SMP2 27 张截图 + 双门禁 PASS（[S3d-1 状态](docs/status/HPDESK_SHELL_S3D1_RING3_2026-12-26.md)）；
  **S3a 实时状态/控制中心/通知/电源**：新增只读 `SYS_SYSTEM_STATUS(261)` 与桌面专用 `SYS_POWER_ACTION(262)`（写音量/静音与关机/重启仅允许 `/bin/udesk64.elf`）；FULL/COMPACT 顶栏的电池/网络/音频/设置/电源图标实时绘制且可点击（无设备置灰、静音/断网叠状态点、时钟岛未读圆点）；点击齿轮/wifi 打开 400×520 控制中心（主题快捷、NETWORK/AUDIO/BRIGHTNESS/BATTERY/DND 6 卡，音量滑条真实可点拖写 syscall 回读，亮度无 ring3 后端明确 `NO BACKLIGHT DRIVER`/`N/A` 不放可点假控件，POWER/NOTIFICATIONS 入口）；点击电池打开 260×136 电池面板；32 条通知队列、6 秒 toast、四角位置持久化 `/data/k2_notif_pos`、勿扰持久化 `/data/k2_dnd`、通知中心 5 行分页/逐条关闭/清空/键盘 UpDown 与 Esc；电源菜单区分 `EXIT DESKTOP`（回退文本模式）/`REBOOT`/`SHUT DOWN`（先 `ahci64_sync_flush` 再 ACPI 关机）；ACPI `_BIF/_BST/_PSR` 只读接入顶栏/控制中心/电池面板与 Settings Battery 页（无 ACPI 表时如实 `DECLARED / NO READING`、AC `NOT DECLARED`）；Settings Panels 的通知位置可点击切换并即时生效；e1000 link up 时天气卡诚实显示 `Weather N/A / Online - no feed`；后端边界见 `OPEN-DESK-S3A-BACKEND-01`；
  **S3b 切片 3 Accounts/登录账户切换**：`SYS_AUTH` 升到 ABI=3，新增 `LIST`（任意 ring3 只读枚举 `/account.conf` 机主 + `/users.conf` 本地账户，最多 9 项）、`LOGIN`（仅 `udesk64`：机主/本地账户分别校验并设置 owner/role session）、`CHANGE_PW`（`udesk64`/`settings_gui`：按当前 session 改密，机主写 `/account.conf` 并保留 role/adminhash，本地写 `/users.conf`，新口令 6..55，落盘失败回滚）；锁屏登录页默认当前用户，Tab/方向键/点击用户名切换账户，头像首字母与多账户提示联动；Settings Accounts 显示 `CURRENT USER`/`ROLE`/`SIGN-IN ACCOUNTS` 与名单，`CHANGE PASSWORD` 三字段掩码表单含空旧口令/错旧口令/长度/不一致校验，`PASSWORD UPDATED.` 后旧口令拒绝、新口令解锁，重启持久化；30 张截图 + 双门禁 PASS（[S3b3 状态](docs/status/HPDESK_SHELL_S3B3_ACCOUNTS_RING3_2026-12-27.md)）；
  **S3b 切片 4 CJK/中英文切换**：新增 `kernel/fonts/HepuCJK.ttf`（初版 214,968 B / 829 字；S3b5 已扩至 3813 字，见下），`libhepuui` 实现主字体 + CJK 回退、UTF-8 解码、128 槽 48×48 字形缓存与 raw/translated 两套绘制接口（文件名/路径/正文/进程名等用户数据走 raw 不翻译）；新增 `/lang.conf` 语言状态（回退 `/system.conf` 的 `lang=`，默认英文）与 530 条中英目录；`SYS_AUTH` 升到 ABI=4，新增 `CMD_SET_LANG(6)`（仅 `udesk64`/`settings_gui`），写 `/lang.conf` 与 `/system.conf` 并保留时区 `utc_offset_min`（缺失回退 480，支持负值）；Settings System 页提供 `English`/`简体中文` 两按钮即时切换并重绘，桌面/启动器/OOBE（选择即预览）/锁屏/Files/About/Tasks/Calculator/Notes/Editor 中文化，大时钟日期显示 `12月27日 星期日`；切换保留时区与重启持久化，30 张截图 + 双门禁 PASS（[S3b4 状态](docs/status/HPDESK_SHELL_S3B4_CJK_LANG_RING3_2026-12-27.md)）；
  内置应用随主题 1/2/3
  同步换肤；Terminal 使用 ASCII 等宽子集 `OpenMonoNerd-ASCII.ttf`（14 px/cell 9，`COLS=78`）；
  **S3b 切片 5 ring3 拼音 IME/锁屏淡出**：内核输入 ABI 的 KEY 事件在 `ev.buttons` 高 8 位上报 Ctrl/Shift/Alt/Win 修饰键；`libhepuui` 新增 `ui_ime.c`（移植共享 IME 词库与候选/翻页/词频，`/data/ime/freq.txt`）与 `ui_ime_cfg.c`（`/data/ime.conf`），`desk.h`/`desk_client.c` 增 `HDESK_MSG_TEXT_CARET=9`/`HDESK_EV_TEXT=4`/`hdesk_poll_event_ex`/`hdesk_set_text_caret`；`desk_shell.c` 加全局 IME（候选条 560×62 深色跟随光标，1–9/鼠标点选、0 翻页、`Ctrl+Space` 切中英、无候选提交原始拼音，锁屏/OOBE/口令框不进入 IME）与锁屏 320ms 揭示/解锁淡出；Editor/Notes/Terminal/shell 支持 UTF-8 提交与整字退格；Settings Input 页三行真实控件（模式/候选 5/7/9/词频）写配置并同步 `Ctrl+Space`；`HepuCJK.ttf` 扩至 3813 字（678,624 B，DroidSansFallbackFull Apache-2.0 + DejaVu 标点，生成脚本 `tools/fonts/build_hepu_cjk.py`，`HUI_CJK_BUF_SIZE` 704 KB）；修复 64 位 ext2 SMP 并发元数据损坏（`ext2_read_inode/write_inode` 与 lookup/list/read 事务锁，连续 4/4 `freq_probe` 通过、rootfs `e2fsck -fn` 0 错误）；28 张截图 + 双门禁 PASS（[S3b5 状态](docs/status/HPDESK_SHELL_S3B5_IME_LOCK_2026-12-27.md)）；
  Settings 为 800×540 8 页设置中心（Appearance / Panels / System / About / Display / Accounts / Battery / Input）：Appearance 提供 3 主题、6 套壁纸、5 种布局与 3 种顶栏模式真实设置，About 显示只读信息，Accounts 显示当前用户/角色/登录账户并支持改密（S3b 切片 3），System 提供 English/简体中文实时语言切换（S3b 切片 4），Input 提供输入法模式/每页候选/记住词频三行真实设置（S3b 切片 5），Battery 只读 ACPI、Panels 通知位置可切，其余未接项禁用并标注 `PENDING BACKEND`；支持鼠标导航、Up/Down 翻页与 Esc 关闭。壁纸包括：`DEFAULT`（运行时解码 `/usr/share/wallpapers/wallpaper.png`）、`WARM`
  （`wallpaper-1.png`）、`SANTORINI`（`wallpaper-2.png`，1600×900）、`DUSK`、`OCEAN`、`SOLID`，以及
  5 种真实布局（`FILL` 等比覆盖裁剪 / `FIT` 完整留边 / `STRETCH` 非等比铺满 / `TILE` 原尺寸平铺 /
  `CENTER` 原尺寸居中），配置写入 `/data/k2_wallpaper`、`/data/k2_wallpaper_layout`（旧编号一次迁移）
  并在重启后保持，留边/底色随主题 1/2/3 联动；顶栏显示模式也可在 Settings 切换：`FULL`（默认 hpdesk
  全宽胶囊）/ `COMPACT`（三胶囊悬浮样式）/ `HIDDEN`（隐藏顶栏，窗口可上移），写 `/data/k2_topbar`
  即时生效并重启保持，FULL/COMPACT 随主题 1/2/3 换色；顶栏左区 `APPS`（COMPACT 为 `HEPU` 胶囊）或空桌面空格可唤起 hpdesk 同源 500×350 独立程序启动器（搜索前缀过滤、6 列×3 行图标网格、方向键/回车/Esc/鼠标点选/滚动条），内置 6 应用与 16 个外部 HUG3 应用统一列出，外部应用沿用 `hepu-runapp`，缺库/启动失败时弹出模态 `LAUNCH FAILED` 对话框（`OK` 或 Enter/Esc 关闭）；鼠标滚轮已由 P2-2 扩展 64 位 `SYS_INPUT_POLL` 滚轮增量并接入侧栏/启动器/Files·Terminal·Tasks·Settings（`OPEN-DESK-WHEEL-01` 已关闭）；桌面失败/退出回退 80×25 帧缓冲文本控制台。
  `hpdesk` 保留为正统外观/能力基线，按
  [桌面外观迁入路线](docs/planning/DESKTOP_APPEARANCE_MIGRATION_2026-12-26.md) 逐项迁入；
  控制中心、锁屏/口令登录、图形 OOBE 首启向导（S3b 切片1/2）、Settings Accounts 改密与登录账户切换（S3b 切片3）、CJK 字体回退与 English/中文实时切换（S3b 切片4）、ring3 拼音 IME 与 Settings Input 页/锁屏揭示解锁淡出（S3b 切片5）已迁入；实时天气等完整能力尚未迁入
  （CJK 已扩至 3813 字，新增界面中文仍需检查 cmap 覆盖；Terminal shell 自身输出仍英文；PNG 解码支持 8-bit 非隔行 ≤1600×900），不作为默认能力宣称；
  4K 后台缓冲、运行中分辨率切换与 EDID 探测在 64 位图形路径保留。
- **2026-12-28 桌面 P2-3 更新（控制中心三页 / Panels 双开关 / EDID 自动缩放 / 系统托盘）**：顶栏 FULL/COMPACT 新增系统托盘胶囊（空闲 `TRAY 0`，运行中显示首字母片或数量），点开 `SYSTEM TRAY` 可看运行应用标题、`WS n`、`PID` 与 `ACTIVE/BACKGROUND/MINIMIZED/OTHER WORKSPACE` 等状态，支持滚轮/上下键滚动与点击行跨工作区聚焦置顶，200% 宽回退至 APPS 与时钟岛之间；控制中心左侧三页 `QUICK CONTROLS`（6 状态砖 + 音量条，无后端如实 N/A）/ `DEVICES`（真实网络/音频/电源/显示摘要 + 打开 Settings/Tasks 按钮）/ `AUDIO`（大号音量值/滑条/MUTE/输出设备状态）；Settings Panels 扩为 8 开关 12 行并新增 `DYNAMIC ISLAND` 与 `CONTROL CENTER` 开关，Display UI SCALE 扩 `AUTO / 100% / 125% / 150% / 200%`，AUTO 仅在 EDID 有物理尺寸且 DPI>200 时取 150%，否则 100%。详见 [P2-3 状态](docs/status/HPDESK_SHELL02_TRAY_CONTROL_CENTER_2026-12-28.md) 与 `docs/status/evidence-hpdesk-p2-3-tray-2026-12-28/`。
- **Linux 用户态与图形兼容**：64 位动态 glibc ELF、pthread、TLS、dlopen、socket、fork、
  最小 `/proc`；32 位 i386 动态 ELF、fork/exec/pipe2、socketcall 与 pthread 已接通。
  Linux fbdev `/dev/fb0`、SDL 1.2 fbcon 完整后端（真实游戏 sopwith 1.8.4 全屏可玩）、
  真 Xorg on fbdev、Mesa 10.3.2 classic swrast/llvmpipe GLX（`glxgears` 34.6–37.8 FPS）；
  OSMesa 三角形 142 FPS。
- **网络**：e1000 / RTL8139 真实网卡；Ethernet/ARP/IPv4/ICMP；IPv6、ICMPv6、NDP、
  RS/RA、SLAAC、DAD、MLDv2、ICMPv6 Redirect、64KB 入站分片重组、RA 生命周期与 RDNSS；
  DHCPv4 首次获取；UDP/TCP（RTO/NewReno/RST/Nagle/延迟 ACK/TXQ 等健壮性收口）；
  64 位 BSD socket API 与 `ifconfig`/`route`/`netstat` 诊断；HTTP/1.1
  GET/POST/HEAD/302/chunked；HTTPS TLS 1.2 RSA-AES128-GCM GET；远程 syslog
  UDP/TCP/TLS。DNS 抗投毒基线：CSPRNG 随机事务 ID 与每次查询随机 UDP 源端口、
  严格源/ID/问题区校验、answer owner/CNAME 链归属与环拒绝、清洗后缓存、仅使用 DHCP DNS、
  `dns <host>|stats|flush` 诊断。
- **文件、进程与系统服务**：ext2 读写、VFS、多分区挂载、`mkfs`、`fsck` 安全子集；
  64 位 COW fork、clone 线程、SMP2、swap 压力闭环；residentd 用户态服务与
  UDP/TCP/TLS syslog。
- **原生工具链**：系统内 TCC 编译并运行 hello、`hbuild` 打包、`hug` 安装启动、
  TCC stage2 自举、崩溃地址 `addr2line` 映射（Gate G1/G2/G3/G5）。
- **构建**：本机 `gcc -m32/-m64` 直接编译，不需要交叉工具链；最终由
  `tools/build_uefi_dual.py` 产出 256 MB UEFI 双内核镜像。

## 32 位与 64 位

**64 位主线**  
`x86_64` · UEFI / Legacy stage2 · PS/2 + USB HID · e1000 / RTL8139 · 1 GB 起 ·
默认 ring3 用户态 `desk_shell` 桌面（`/bin/udesk64.elf`）；失败或退出回退文本控制台 + shell。

**32 位并行内核**  
`i386` · MBR stage2 / multiboot · PS/2 · e1000 / RTL8139 · 256 MB 起 ·
默认 ring3 `udesk` 窗口合成器（32 位保留旧回退路径；64 位不注册/不回退 `hpdesk`）。

两支内核共用桌面注册表与绘制路径：64 位默认是 `desk_shell`（用户态窗口管理 + hpdesk 风格
左侧栏应用网格、最小化/最大化/任务条等），32 位保留 ring3 合成器闭环。`hpdesk` 源码仍保留在
树中作为正统外观/能力基线，不再是 64 位默认或回退路径，也不再按“待退役”处理；完整迁入按
[桌面外观迁入路线](docs/planning/DESKTOP_APPEARANCE_MIGRATION_2026-12-26.md) 推进。所有硬件结论
仍以 QEMU 为主，真机只做过有限验证。

## 当前状态

**发布基线：v0.69.1**（2026-12-11，M70：多分辨率与 EDID，4K 后台缓冲按需增长）。
**发布候选：v0.69.3**（2026-12-13，Android Limbo 桌面修复、Dock 命中区、拖动脏区与
M0 门禁稳定性），Legacy 10/10 + UEFI 3/3 与 `check_docs` 已过，待真机复测后打 tag/Release。
当前 `main` 已继续推进到 2026-12-19，以下内容属于 0.69.3 候选之后的开发主线工作。

- **网络（2026-12-18 → 12-19）**：P0-1/P0-2 socket 与 select/poll 收口；P0-3 TCP/UDP
  健壮性；P0-4 网络诊断与 Linux errno 映射；P0-5 DNS 抗投毒基线（含 38 条断言的真实
  QEMU e1000 注入门禁）；P1-1 IPv6 补全（DAD/MLDv2/Redirect/64KB 重组/RA 生命周期/RDNSS）。
  → [网络栈现状](docs/status/NET64_STACK_2026-12-18.md) · [IPv6 补全](docs/status/IPV6_FULL_P1_1_2026-12-19.md) · [DNS 抗投毒](docs/status/DNS_ANTI_POISON_P0_5_2026-12-19.md)
- **M5 过渡取证（2026-12-18）**：32 位 `steamcmd` 已能通过 32 位 ABI 启动、完成 manifest
  验签并进入自更新下载（长跑最高到约 74% 后卡在 30728 / 41429 KB），**尚未完成自更新、
  登录、CS 1.6 资源拉取或 xash3d 实跑，不计 M5 完成**。
  → [M5-00 状态](docs/status/M5_00_STEAMCMD_ABI_2026-12-18.md)
- **图形与性能（2026-12-16 → 12-17）**：真 Xorg on fbdev、Mesa GLX 与 OSMesa 已通；
  M2-09 桌面动画/心跳修复把静态渲染 ratio 从 97% 降到 1%；M2-10 系列把启动周期从
  4.57G 压到 0.31G（-93%）。1080p/KVM/真机 CPU 占用尚未实测。
  → [系统评估与复盘](docs/status/SYSTEM_ASSESSMENT_2026-12-17.md) · [性能 M2-10](docs/status/PERF_M2_10_2026-12-17.md)
- **Linux 兼容与门禁**：M1 六探针（pthread/TLS/dlopen/socket/proc/fork）、M2-01..08
  （fbdev/SDL/输入/Xorg/GLX）已通过真实 QEMU 验收；P0 可靠性项（ATA PIO 错误恢复、
  GLX 退出链、32 位 fork 门禁、unmapped 用户线程清理）已收口；最新完整 `gate64`
  含 KUnit 48/48 PASS。
- **发布版本内容（0.69.1）**：M70 多分辨率/EDID 与显示模式表；M69 16bpp 扫描输出；
  M68 任务管理器/Files/Settings/Calculator/Notes/About 与壁纸交叉淡化；M67 IPC 邮箱、
  `fsck --fix`、图形登录多账户与安装器保留 `/cfg`；M66 SWAP-01 存储/缓存/输入修复。
  → [版本记录](docs/status/VERSIONING.md) · [M70 模式探测](docs/status/evidence-m70-1-modes-2026-12-10/README.md)

**边界要看清：**

- **真机与虚拟化**：主要证据来自 QEMU TCG；KVM/真机 10 次基线未跑。换机器最可能踩
  VBE 模式号与显存起始、PCI 多级桥 BAR 落点、AHCI 厂商差异。
- **M5 尚未完成**：`steamcmd` 自更新尚未完成，Steam 客户端 GUI、xash3d、CS 1.6 实测未开始；
  `Steam 跑宿主 + HepuOS 当客户端` 只作对照，不算 M5。浏览器 Dillo 仍只是规划文档。
- **网络边界**：未实现 DHCPv6、出站 IPv6 分片、IPsec ESP；RDNSS 未接入 DNS 解析器；
  DNS 仅实测 A 与 CNAME 链，未做 DNSSEC/DoT/DoH、EDNS0、负缓存、`resolv.conf` 搜索域；
  TLS 仍为 1.2 RSA-AES128-GCM GET，不支持 TLS 1.3/ECDHE/ECDSA、HTTPS POST/HEAD；
  DHCPv4 续租/重绑/RELEASE 未做运行验收；`ifconfig` 显示地址不一致与 `g_tcp_lock`
  理论重入风险待查。以上边界均已列明，不计作完成。
- **硬件与日常化**：WiFi、GPU 硬件加速、音频 codec（无“SDL 播放 wav 出声”验收）、
  摄像头、GPS、NVMe、Secure Boot 未对接；包管理/更新回滚/恢复、30 天不依赖宿主的长跑未做；
  安装器真机双盘、USB 写盘与高 LBA 真机、图标字体全量管线仍待收口。
- **32 位**：默认 `udesk` 是最小 ring3 窗口合成器，不等于 64 位 `desk_shell` 桌面；
- **64 位桌面边界**：文本回退控制台仅支持 ASCII 可见字符（中文无字形）；图形 OOBE 首启向导已接入 `desk_shell`（S3b 切片 2：无账户首启触发，`skip_oobe: 1` 保留兜底；切片 4 起支持选择语言即时预览中英文并中文化文案）；hpdesk 外观/壁纸/启动器/8 页设置中心/窗口管理与工作区/右键菜单/真实 resize-reflow/控制中心/通知/实时状态/电源菜单已迁入（S2/S3a），窗口管理高级版（32 窗/9 工作区/六布局与窗口规则/Columns 横向滚动/Win+D/Ctrl+W）与滚轮 ABI 已由 P2-2 迁入，锁屏、口令登录、图形 OOBE（S3b 切片1/2）、Settings Accounts 改密与登录账户切换（S3b 切片3）、CJK 字体回退与 English/中文实时切换（S3b 切片4）已迁入，IME 模式/候选/词频、Settings Input 页三控件与锁屏揭示/解锁淡出已由 S3b 切片 5 迁入，但显示缩放与屏保、联网天气/桌面组件/系统工具套件（Device/Disk/Log）与 Notes/Terminal 深度仍未迁（OOBE 时区已落盘并由内核恢复，顶栏/Files 统一显示仍见 `OPEN-DESK-TZ-01`，Settings System 日期时间/存储/系统更新已接只读 `sys_systools`，自造“服务与启动”占位已清理），CJK 已扩至 3813 字（新增界面中文仍需检查 cmap 覆盖）；S3d-1 已补 Tasks 结束任务、Files 文件动作/查看器、Editor、About，S3a 亮度/媒体/托盘/WiFi 软开关缺后端见 `OPEN-DESK-S3A-BACKEND-01`；单层右键菜单暂无多级子菜单故预测锥未启用，鼠标滚轮已由 P2-2 接入侧栏/启动器/Columns/应用（`OPEN-DESK-WHEEL-01` 已关闭；Tasks 夹具未超行数只验证路由+夹紧，Settings System 浮层滚轮未单独截图），极小车窗/拖拽实时重排边界见 `OPEN-DESK-TINY-REFLOW-01`，ext2 inode 属性跨调用 RMW 残留见 `OPEN-FS-INODE-ATTR-01`；2026-12-28 P2-2 后续修复已让 100% 收起态任务栏贴底/Dock 展开时临时上移让位、Tasks 338px 窄宽页脚完整且 200% TILE 167px 三按钮全显，200%+TILE 三窗 Tasks 内容区 5 列挤压残留登记 `OPEN-DESK-TASKS-TINY-01`（P3，见 [修复状态](docs/status/HPDESK_TASKBAR_DOCK_FOOTER_FIX_2026-12-28.md)）；2026-12-28 终端配色已按用户要求收敛为黑色半透明底 + 仅终端内部绿色文字 + 黑色半透明中性标题栏（灰白文字/图标/按钮、无绿色描边，仅 TERMINAL，固定 alpha 合成非模糊；100%/TILE/200% 已测，见 [终端配色状态](docs/status/HPDESK_TERMINAL_DARK_SCHEME_2026-12-28.md)，窄列终端页脚已由 P3 自适应页脚收口（`OPEN-DESK-TERM-COMPACT-01` 关闭）；P3 同时关闭 Files compact 两行页脚（`OPEN-DESK-FILES-COMPACT-01`）并清理 Settings 占位文案、补 Battery 固定电源计划只读行（见 [P3 状态](docs/status/HPDESK_P3_CLEANUP_COMPACT_2026-12-28.md)））；
  `/proc` 目前只有 4 个只读文件，复杂 Linux 程序长尾 syscall 仍需按真实程序补齐。
- **工程与工具链**：CI 目前只覆盖构建 + QEMU 启动冒烟；完整 `gate64`/G1/G4 仍依赖本地
  构建缓存与脚本；原生 GUI SDK 与从零复现全工具链的门禁尚未完成。

详细未关闭项见 [`OPEN_BUGS.md`](docs/status/OPEN_BUGS.md)，优先级见
[`ROADMAP.md`](docs/planning/ROADMAP.md)。

## 界面

<p align="center">
  <a href="docs/assets/desktop-default-png-2026-12-26.png" title="点击查看原图"><img src="docs/assets/desktop-default-png-2026-12-26.png" width="860" alt="赫普OS 64 位 ring3 桌面（S2b③b：PNG 默认壁纸）"></a>
  <br>
  <sub>64 位默认桌面 desk_shell · S2b③b：运行时解码 /usr/share/wallpapers/wallpaper.png 作为默认壁纸 + 全宽顶栏 + 居中时钟岛 + 位图状态图标 + 48 px DejaVu TTF 时钟/20 px 日期 + Xcursor（QEMU 1024×768 实拍，2026-12-26）· 点击图片查看原图</sub>
</p>

<p align="center">
  <a href="docs/assets/sidebar-apps-hpdesk-icons-s2b3-2026-12-26.png" title="点击查看原图"><img src="docs/assets/sidebar-apps-hpdesk-icons-s2b3-2026-12-26.png" width="860" alt="左侧栏 Apps 图标网格：hpdesk 同源图标位图"></a>
  <br>
  <sub>左侧可收起 `APPS` / `WEATHER` 侧栏：280×500 面板、3 列 80×88 图标格，hpdesk 同源 32 px 图标位图 + 10 px 换行标签</sub>
</p>

<p align="center">
  <a href="docs/assets/launcher-hpdesk-s2c-2026-12-26.png" title="点击查看原图"><img src="docs/assets/launcher-hpdesk-s2c-2026-12-26.png" width="860" alt="S2c 独立程序启动器（hpdesk 同源 500×350 搜索卡片）"></a>
  <br>
  <sub>S2c 独立程序启动器：顶栏左区 <code>APPS</code> / COMPACT 左胶囊 / 空桌面空格唤起，500×350 搜索卡片、前缀过滤、6 列×3 行网格（内置 6 + 外部 16 统一列出）与滚动条（QEMU 1024×768 实拍，2026-12-26）</sub>
</p>

<p align="center">
  <a href="docs/assets/sidebar-16apps-scroll-s2c-2026-12-26.png" title="点击查看原图"><img src="docs/assets/sidebar-16apps-scroll-s2c-2026-12-26.png" width="860" alt="S2c 侧栏 16 外部应用槽位与滚动条"></a>
  <br>
  <sub>S2c 侧栏：外部 HUG3 槽位 8→16，4 行×3 列可见 + 右侧滚动条，收起状态持久化 <code>/data/k2_sidebar_open</code>（16 外部夹具镜像，22 应用）</sub>
</p>

<p align="center">
  <a href="docs/assets/settings-s2d-appearance-2026-12-26.png" title="点击查看原图"><img src="docs/assets/settings-s2d-appearance-2026-12-26.png" width="860" alt="S2d 设置中心 Appearance 页"></a>
  <br>
  <sub>S2d 设置中心：800×540，8 页左栏导航；Appearance 真实后端（3 主题 / 6 壁纸 / 5 布局 / 3 顶栏模式），底部实时显示当前生效值（QEMU 1024×768 实拍，2026-12-26）</sub>
</p>

<p align="center">
  <a href="docs/assets/settings-s2d-dark-options-2026-12-26.png" title="点击查看原图"><img src="docs/assets/settings-s2d-dark-options-2026-12-26.png" width="860" alt="S2d 设置中心深色主题与 DUSK/STRETCH/COMPACT"></a>
  <br>
  <sub>S2d：点击主题 2 即时切 DEEP TEAL 深色，再选 DUSK 壁纸、STRETCH 布局、COMPACT 顶栏；desk_shell 串口确认联动生效</sub>
</p>

<p align="center">
  <a href="docs/assets/settings-s2d-pending-2026-12-26.png" title="点击查看原图"><img src="docs/assets/settings-s2d-pending-2026-12-26.png" width="860" alt="S2d 设置中心 Input 待后端页"></a>
  <br>
  <sub>S2d：Panels/System/Display/Accounts/Battery/Input 无后端项禁用并标注 <code>PENDING BACKEND</code>，点击只打日志、不做假开关</sub>
</p>

<p align="center">
  <a href="docs/assets/settings-s2d-about-2026-12-26.png" title="点击查看原图"><img src="docs/assets/settings-s2d-about-2026-12-26.png" width="860" alt="S2d 设置中心 About 只读页"></a>
  <br>
  <sub>S2d：About 真实只读信息（HEPUOS 0.69.3 / <code>/bin/udesk64.elf</code> ring3 / x86_64 / IPC+SHM / 文本回退）</sub>
</p>

<p align="center">
  <a href="docs/assets/desktop-s2e-16-windows-2026-12-26.png" title="点击查看原图"><img src="docs/assets/desktop-s2e-16-windows-2026-12-26.png" width="860" alt="S2e 16 窗口上限与任务条压缩"></a>
  <br>
  <sub>S2e 窗口管理与工作区（S2f 单实例规则之前的容量压测）：连续打开 16 个 Calculator 全部接入，16 个任务条 chip 自动压缩单行；第 17 个被拒绝（<code>window table full</code>），同步把 SHM 段 8→32、用户进程槽 16→24、IPC 队列 16→24 并迁移 Stage2 页表；S2f 起内置应用单实例，重复点击只聚焦原窗（QEMU 1024×768 SMP2 实拍，2026-12-26）</sub>
</p>

<p align="center">
  <a href="docs/assets/desktop-s2e-window-ctx-2026-12-26.png" title="点击查看原图"><img src="docs/assets/desktop-s2e-window-ctx-2026-12-26.png" width="860" alt="S2e 窗口右键菜单"></a>
  <br>
  <sub>S2e 窗口右键菜单 CLOSE / CANCEL：贴边自动翻转、24px 外沿容错热区与 180ms 悬停延迟关闭；修复 QEMU usb-tablet 右键被误判为 Report ID 2 的内核解析缺陷</sub>
</p>

<p align="center">
  <a href="docs/assets/desktop-s2e-switcher-2026-12-26.png" title="点击查看原图"><img src="docs/assets/desktop-s2e-switcher-2026-12-26.png" width="860" alt="S2e 任务切换器"></a>
  <br>
  <sub>S2e 任务切换器（F1/Tab 循环、Enter 切换、Esc 取消）与 S2e 贴靠/平铺/全屏/4 工作区同批验证，<code>gate64 desktop/shell --smp 2</code> 双 PASS</sub>
</p>

<p align="center">
  <a href="docs/assets/desktop-s2f-files-properties-2026-12-26.png" title="点击查看原图"><img src="docs/assets/desktop-s2f-files-properties-2026-12-26.png" width="860" alt="S2f Files 属性浮层与权限开关"></a>
  <br>
  <sub>S2f Files 行右键属性：文件类型、修改/变更时间、创建时间如实 N/A（EXT2 无 birth time）、OPENS WITH、权限 R/W/X 开关与 APPLY（<code>SYS_CHMOD</code>）；同日补 NAME/MODIFIED/SIZE 日期列</sub>
</p>

<p align="center">
  <a href="docs/assets/desktop-s2g-tiled-native-2026-12-26.png" title="点击查看原图"><img src="docs/assets/desktop-s2g-tiled-native-2026-12-26.png" width="860" alt="S2g F9 平铺原生 reflow"></a>
  <br>
  <sub>S2g F9 两窗平铺（506×638）：Files 与 Calculator 收到 <code>HDESK_EV_RESIZE</code> 后原生重排，不再拉伸整窗位图；Calculator 实点 <code>7+8=15</code> 命中新网格（QEMU 1024×768 SMP2 实拍，2026-12-26）</sub>
</p>

<p align="center">
  <a href="docs/assets/desktop-s2g-six-window-2026-12-26.png" title="点击查看原图"><img src="docs/assets/desktop-s2g-six-window-2026-12-26.png" width="860" alt="S2g 六窗平铺与矮窗适配"></a>
  <br>
  <sub>S2g 六内置应用 F9 平铺到 506×191：Calculator 压缩显示区后四行按键完整可操作；Settings 以明确小窗提示代替重叠控件（滚动/紧凑布局登记 <code>OPEN-DESK-TINY-REFLOW-01</code>）；<code>gate64 desktop/shell --smp 2</code> 双 PASS</sub>
</p>

<p align="center">
  <a href="docs/assets/desktop-s3a-control-center-2026-12-26.png" title="点击查看原图"><img src="docs/assets/desktop-s3a-control-center-2026-12-26.png" width="860" alt="S3a 控制中心（e1000 + AC97 实时状态）"></a>
  <br>
  <sub>S3a 控制中心：真设备镜像（e1000 + AC97）显示 LINK UP / 1 ADAPTER、AC97 READY / VOL 75%，6 张状态卡与 POWER / NOTIFICATIONS 入口；默认无设备镜像如实显示 NO DRIVER / NO AC97 / NO BACKLIGHT DRIVER（QEMU 1024×768 SMP2 实拍，2026-12-26）</sub>
</p>

<p align="center">
  <a href="docs/assets/desktop-s3a-notifications-2026-12-26.png" title="点击查看原图"><img src="docs/assets/desktop-s3a-notifications-2026-12-26.png" width="860" alt="S3a 通知中心分页"></a>
  <br>
  <sub>S3a 通知中心：连续切换主题生成 7 条通知，5 行/页显示 <code>2-6 / 7</code>，键盘 Up/Down 翻页、逐条 X 关闭、CLEAR ALL/CLOSE 与 Esc 关闭均有串口与截图证据</sub>
</p>

<p align="center">
  <a href="docs/assets/desktop-s3a-compact-topbar-2026-12-26.png" title="点击查看原图"><img src="docs/assets/desktop-s3a-compact-topbar-2026-12-26.png" width="860" alt="S3a COMPACT 顶栏实时状态"></a>
  <br>
  <sub>S3a COMPACT 三胶囊顶栏：状态图标实时可点击，静音/断网叠状态点；FULL/COMPACT 均随主题 1/2/3 换色</sub>
</p>

<p align="center">
  <a href="docs/assets/desktop-s3a-battery-settings-2026-12-26.png" title="点击查看原图"><img src="docs/assets/desktop-s3a-battery-settings-2026-12-26.png" width="860" alt="S3a Settings Battery 只读页"></a>
  <br>
  <sub>S3a Settings Battery 页：真实只读 ACPI 行（无 ACPI 表时 DECLARED / NO READING、AC NOT DECLARED），不伪造电量；Panels 的通知位置可点击切换四角</sub>
</p>

<p align="center">
  <a href="docs/assets/desktop-s3a-power-menu-2026-12-26.png" title="点击查看原图"><img src="docs/assets/desktop-s3a-power-menu-2026-12-26.png" width="860" alt="S3a 电源菜单"></a>
  <br>
  <sub>S3a 电源菜单：区分 EXIT DESKTOP（降级 80×25 文本控制台）、REBOOT 与 SHUT DOWN（真实 ACPI 关机，QEMU rc=0）；重启后再次进入桌面也已实测</sub>
</p>

<p align="center">
  <a href="docs/assets/settings-wallpaper-png-2026-12-26.png" title="点击查看原图"><img src="docs/assets/settings-wallpaper-png-2026-12-26.png" width="860" alt="Settings 壁纸与顶栏模式（S2b 历史单页）"></a>
  <br>
  <sub>S2b 历史单页 Settings：6 套壁纸、5 种布局与顶栏模式；S2d 已替换为 8 页设置中心</sub>
</p>

<p align="center">
  <a href="docs/assets/wallpaper-santorini-fill-2026-12-26.png" title="点击查看原图"><img src="docs/assets/wallpaper-santorini-fill-2026-12-26.png" width="860" alt="SANTORINI PNG 壁纸 FILL 布局"></a>
  <br>
  <sub>PNG 壁纸 SANTORINI（wallpaper-2.png，1600×900）· FILL：等比覆盖全屏并居中裁剪溢出（QEMU 1024×768 实拍）</sub>
</p>

<p align="center">
  <a href="docs/assets/wallpaper-santorini-stretch-2026-12-26.png" title="点击查看原图"><img src="docs/assets/wallpaper-santorini-stretch-2026-12-26.png" width="860" alt="SANTORINI PNG 壁纸 STRETCH 布局"></a>
  <br>
  <sub>同一张 SANTORINI 的 STRETCH 布局：忽略宽高比直接铺满 1024×768，与 FILL 有可见几何差异；FIT 上下留主题底色、CENTER 原尺寸居中、TILE 原尺寸平铺可切换</sub>
</p>

<p align="center">
  <a href="docs/assets/wallpaper-default-tile-2026-12-26.png" title="点击查看原图"><img src="docs/assets/wallpaper-default-tile-2026-12-26.png" width="860" alt="DEFAULT PNG 壁纸 TILE 布局"></a>
  <br>
  <sub>DEFAULT 壁纸（512×288）+ TILE：按源图原始尺寸平铺，1024×768 上可见 2 列×3 行重复分块（末行截断）</sub>
</p>

<p align="center">
  <a href="docs/assets/desktop-topbar-compact-2026-12-26.png" title="点击查看原图"><img src="docs/assets/desktop-topbar-compact-2026-12-26.png" width="860" alt="顶栏 COMPACT 三胶囊样式"></a>
  <br>
  <sub>顶栏 COMPACT：三胶囊悬浮样式（左 3 点 + HEPU / 中时钟 / 右 4 枚状态位图），随主题 1/2/3 同步换色</sub>
</p>

<p align="center">
  <a href="docs/assets/desktop-topbar-hidden-2026-12-26.png" title="点击查看原图"><img src="docs/assets/desktop-topbar-hidden-2026-12-26.png" width="860" alt="顶栏 HIDDEN 隐藏样式"></a>
  <br>
  <sub>顶栏 HIDDEN：隐藏顶栏与时钟岛，保留侧栏把手/大时钟/日期/天气卡；可经侧栏进入 Settings 切回 FULL/COMPACT</sub>
</p>

<p align="center">
  <a href="docs/assets/terminal-mono-s2b3-2026-12-26.png" title="点击查看原图"><img src="docs/assets/terminal-mono-s2b3-2026-12-26.png" width="860" alt="S2b③a Terminal 等宽字体与键盘输入"></a>
  <br>
  <sub>Terminal：ASCII 等宽子集 `OpenMonoNerd-ASCII.ttf`（14 px/cell 9，`COLS=78`），实拍键盘输入 `echo hi` → `hi` 正常回显</sub>
</p>

<p align="center">
  <a href="docs/assets/six-windows-hpdesk-fonts-s2b3-2026-12-26.png" title="点击查看原图"><img src="docs/assets/six-windows-hpdesk-fonts-s2b3-2026-12-26.png" width="860" alt="S2b③a 六窗口并存与 TTF 标题栏"></a>
  <br>
  <sub>S2b③a：6 窗口并存（Terminal/Settings/Files/Calculator/Tasks/Notes），TTF 标题栏/正文/任务条文字对齐</sub>
</p>

<details>
<summary><b>更多实拍：旧版内核桌面能力参照 / 应用栏 / 终端 / Settings / 任务管理器 / 32 位合成器</b></summary>
<br>

<p align="center">
  <a href="docs/assets/sidebar-apps-0.69.3-2026-12-19.png" title="点击查看原图"><img src="docs/assets/sidebar-apps-0.69.3-2026-12-19.png" width="640" alt="应用栏"></a>
  <br>
  <sub>应用栏：Terminal / Files / Browser / Settings / Editor / Calculator / Notes / Task Manager / App Store / About / Device Manager / Disk Manager</sub>
</p>

<p align="center">
  <a href="docs/assets/terminal-sysinfo-0.69.3-2026-12-19.png" title="点击查看原图"><img src="docs/assets/terminal-sysinfo-0.69.3-2026-12-19.png" width="640" alt="终端"></a>
  <br>
  <sub>终端：`uname -a`、`mem`、`ps` 输出（HepuOS 64-bit Kernel v0.69.3）</sub>
</p>

<p align="center">
  <a href="docs/assets/settings-display-0.69.3-2026-12-19.png" title="点击查看原图"><img src="docs/assets/settings-display-0.69.3-2026-12-19.png" width="640" alt="Settings 显示页"></a>
  <br>
  <sub>Settings → Display：当前 1024×768、显示器首选模式、运行时支持模式与 UI 缩放</sub>
</p>

<p align="center">
  <a href="docs/assets/settings-appearance-0.69.3-2026-12-19.png" title="点击查看原图"><img src="docs/assets/settings-appearance-0.69.3-2026-12-19.png" width="640" alt="Settings 外观页"></a>
  <br>
  <sub>Settings → Appearance：主题、8 个强调色、字体、时钟大小、壁纸与 UI 缩放</sub>
</p>

<p align="center">
  <a href="docs/assets/task-manager-0.69.3-2026-12-19.png" title="点击查看原图"><img src="docs/assets/task-manager-0.69.3-2026-12-19.png" width="640" alt="任务管理器"></a>
  <br>
  <sub>任务管理器：HEPU OS v0.69.3 · 64-bit SMP · 2 cores · 1023 MB · 进程与实时负载</sub>
</p>

<p align="center">
  <a href="docs/assets/task-manager-devices-0.69.3-2026-12-19.png" title="点击查看原图"><img src="docs/assets/task-manager-devices-0.69.3-2026-12-19.png" width="640" alt="任务管理器设备页"></a>
  <br>
  <sub>任务管理器 → Devices：IDE / RTC / PIT / PS2 Keyboard / PS2 Mouse / PCI / AHCI / USB 驱动状态</sub>
</p>

<p align="center">
  <a href="docs/assets/login-screen-0.69.3-2026-12-19.png" title="点击查看原图"><img src="docs/assets/login-screen-0.69.3-2026-12-19.png" width="520" alt="登录界面"></a>
  <br>
  <sub>锁屏账户解锁：头像、密码框、虚拟键盘 / 电源按钮与版本号</sub>
</p>

<p align="center">
  <a href="docs/assets/lock-screen-0.69.3-2026-12-19.png" title="点击查看原图"><img src="docs/assets/lock-screen-0.69.3-2026-12-19.png" width="520" alt="锁屏"></a>
  <br>
  <sub>锁屏：大时钟、日期、解锁提示与 HEPU OS 0.69.3 版本号</sub>
</p>

<p align="center">
  <a href="docs/assets/desktop-32-udesk-0.69.3-2026-12-19.png" title="点击查看原图"><img src="docs/assets/desktop-32-udesk-0.69.3-2026-12-19.png" width="640" alt="32 位 ring3 窗口合成器"></a>
  <br>
  <sub>32 位默认路径：ring3 `udesk` 窗口合成器（窗口列表、Z 序、拖动/关闭、Dock 恢复）</sub>
</p>

</details>

## 从源码构建

需要 Linux 主机、支持 `-m32` 的 `gcc`；镜像脚本还需要 `mtools`、`e2fsprogs`、
`qemu-system-x86` 与 OVMF。

```bash
git clone https://github.com/midongsang/hepu-os.git
cd hepu-os

make -C tools/gnu-efi
make -C tools/hepboot/uefi -B
make -C kernel/arch/x86_64 -j4     # 64 位内核
make -C user -j4                   # 64 位用户态（udesk64.elf + *_gui.elf 等，镜像脚本打包到 /bin）
make -j4                           # 32 位内核
python3 tools/build_uefi_dual.py   # 输出 /tmp/hepu_uefi_dual.img
```

<details>
<summary><b>依赖安装与 QEMU 启动命令</b></summary>

```bash
sudo apt install build-essential gcc-multilib binutils python3 \
  gdisk dosfstools e2fsprogs mtools qemu-system-x86 ovmf
```

```bash
qemu-system-x86_64 \
  -drive if=pflash,format=raw,readonly=on,file=OVMF_CODE_4M.fd \
  -drive if=pflash,format=raw,file=OVMF_VARS_4M.fd \
  -drive format=raw,file=/tmp/hepu_uefi_dual.img \
  -m 1024 -smp 2 -vga std -serial file:/tmp/hepu_serial.log
```

启动到桌面约 50 秒。串口日志混有二进制输出，`grep` 要带 `-a`。真机写盘用 Rufus 的
**DD 模式**，并在固件里打开 UEFI、关闭 CSM/Legacy：镜像 LBA 0 是保护性 MBR，
没有 BIOS 引导代码。

</details>

## 文档

- [系统设计](docs/architecture/DESIGN.md)：从引导、内存、进程到桌面的整体结构。
- [构建指南](docs/guides/BUILD.md)：从源码到双内核 UEFI 镜像。
- [路线图](docs/planning/ROADMAP.md)：现在做到哪、下一步做什么。
- [网络协议栈现状](docs/status/NET64_STACK_2026-12-18.md) 与 [IPv6 补全](docs/status/IPV6_FULL_P1_1_2026-12-19.md)：双栈协议范围与边界。
- [DNS 抗投毒基线](docs/status/DNS_ANTI_POISON_P0_5_2026-12-19.md) 与 [网络协议补齐计划](docs/planning/NETWORK_PROTOCOLS_FULL_PLAN_2026-12-18.md)。
- [系统评估与复盘](docs/status/SYSTEM_ASSESSMENT_2026-12-17.md)：成熟度、短板与路线判断。
- [未关闭问题](docs/status/OPEN_BUGS.md)：仍然开放的内核、驱动与桌面缺口。
- [版本记录](docs/status/VERSIONING.md)：版本号与发布历史。
- [系统调用 ABI](docs/specs/SYSCALL_ABI.md)：32/64 位系统调用契约。
- [全部文档](docs/README.md)。

## 参与

- 讨论：[GitHub Discussions](https://github.com/midongsang/hepu-os/discussions)
- 贡献指南：[`CONTRIBUTING.md`](CONTRIBUTING.md)
- 安全问题：[`SECURITY.md`](SECURITY.md)

## 许可

核心代码采用 **GPLv3**。赫 = 赫然革新、突破壁垒；普 = 普惠自由、全设备通用；
**HEPU** = Hyper Evolve Pure Union。
