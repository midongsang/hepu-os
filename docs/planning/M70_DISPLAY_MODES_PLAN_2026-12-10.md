---
title: M70 显示模式与分辨率方案（2026-12-10）
status: in-progress
sys_version: 0.69.0
updated: 2026-12-10
owner: planning
source_of_truth: docs/architecture/GRAPHICS_STACK.md, docs/planning/TECH_ROADMAP.md
supersedes: null
---

# M70 显示模式与分辨率方案

> 状态：**M70-1 已完成并在 QEMU 两条 VGA 路径验证；M70-2 部分落地；M70-3 未开始**。
> 进度与证据见第 9 节。

## 1. 现状（代码事实）

| 位置 | 现在的行为 | 问题 |
|---|---|---|
| `tools/hepboot/x86_64/stage2_64.S:433-500` | 实模式按固定 7 档降级：`0x144` 1024×768×32 → `0x143` 800×600×32 → `0x141` 640×480×32 → `0x117` 1024×768×16 → `0x114` → `0x105` → `0x103` | 只认这 7 个 mode id；不扫 VBE 模式表，没有 1280×720、1366×768、1920×1080 这些 VBE 模式；不读 `HEPBOOT.CFG`；不读 EDID。Limbo 上只有 `0x117` 可用，所以落到 1024×768×16 —— M69 修的就是这个模式下的显示 |
| `kernel/arch/x86_64/gfx64.c:1901-1932` | 引导器交付了持屏信息就沿用；否则只要 bochs dispi 在，**无条件**切 1920×1080×32；再不行才用 0x6000 的 VBE 值 | 不看宿主机/面板能不能接受；dispi 存在但宿主窗口很小（如 1366×768）时也硬切 FHD |
| `gfx64.c:1803-1822` | 运行时模式表写死 4 档 `{1024×768,1280×720,1600×900,1920×1080}` | 与实际能力无关；`cirrus` 上 dispi 其实支持更多档；Settings 只显示这 4 个 |
| `gfx64.c:1825-1838` | `gfx64_dispi_apply()` 里 `DISPI_BPP` 写死 32 | 运行时切不到 16/24bpp；而 M69 已经支持 16/24bpp 扫描输出 |
| `tools/hepboot/uefi/hepboot_uefi.c:360-440` | UEFI 有真实模式枚举 + 评分（FHD 最高、XGA 保底、16:9 加分、bpp 加分、>2560×1440 扣分），并收集最多 16 个模式 | 评分对"面板原生"无感知；只按死表加分 |
| `hepboot_uefi.c:1917-1920` | 把收集到的模式表写到物理地址 `0x6100`（count + w/h 对） | 只有 UEFI 有；Legacy 路径没有等价物 |
| `hepboot_uefi.c:717-735` | `HEPBOOT.CFG` 的 `resolution=WxH` 可压过评分 | 只有 UEFI 支持；Legacy 完全忽略 |
| `hepboot_uefi.c:331-356` | 读了 EDID，但只用来打印刷新率 | 首选分辨率和物理尺寸都没进决策 |
| `kernel/shared/desktop/hpdesk.c:5029-5078` | Settings 显示页：UEFI 下展示 `0x6100` 的前 4 个模式，并写着"推荐：需要 EDID（当前未检测到）" | 文案已过时；Legacy 下没有模式表可展示 |
| `hpdesk.c:5080-5110` | 4 个写死的分辨率按钮 | 与真实能力脱节 |
| `hpdesk.c:1042-1063` | 已有自动缩放：以 1920×1080 为基准，步进 100/125/150/200%，低于 1080p 夹到 100% | 低分辨率下不会放大 UI（1024×768 只有 100%），手机上字会很小 |
| `hpdesk.c:1014-1031`、`1200-1220`、`1067-1095` | `/display.conf` 持久化 `scale=` / `resolution=` / `shadow=` / `cursor=`；手选压过自动 | 已具备，M70 只需扩展 `resolution` 的消费方 |

一句话：**UEFI 这条路已经有 70% 的东西，Legacy 这条路基本没有；内核和桌面还各自写死了一份模式表。**

## 2. 目标与非目标

**目标（M70 出口）**

1. 任意能出画面的宿主，启动后都能拿到一个"合适"的模式：优先面板原生/EDID 首选，其次不超过面板的最大 32bpp 模式，再退 16bpp，最后保底 1024×768。
2. Legacy 和 UEFI 走同一套选择策略，Legacy 补上 `HEPBOOT.CFG` 与模式表扫描。
3. Settings 显示页列的是**真实可用模式**，不是写死的 4 档；切分辨率后桌面能正确重排。
4. 低分辨率（≤1280×720）自动放大 UI，而不是把 1920×1080 的版面硬挤进去。

**非目标（明确不做）**

- 真机运行时切分辨率：VBE 只能在实模式设模式，长模式下没有 BIOS 可调。真机只做"启动期选择 + 重启生效"。
- 屏幕旋转/竖屏旋转：只做像素尺寸匹配，旋转归 M71。
- EDID 的色彩/时序深挖（色域、HDR、可变刷新率）：只取首选 timing 与物理尺寸。
- 32 位内核同步改造：M70 只做 64 位，32 位保持现状（1024×768 固定），避免把批次摊大。

## 3. 四个取舍（需要你点头）

| 编号 | 取舍 | 结论（2026-12-10 用户确认） | 边界 |
|---|---|---|---|
| D1 | 能不能不重启就切分辨率 | **能切就切**：QEMU dispi 已可即时切；真机 legacy 尝试 VBE 保护模式接口（PMI，`INT 10h AX=4F0A`）做运行时切换，只有 BIOS 明确提供 PMI 时才启用；UEFI 在 `ExitBootServices` 之后 GOP 不可用，只能重启 | 真机 PMI 路径无法在本机验证（没有真机），必须"探测到才启用、启用后设完回读校验、失败回滚"；Settings 必须区分"即时生效"与"重启生效" |
| D2 | 先保谁 | **不做单点优先级**：先做两条路共用的那一层（引导器模式表 + 统一评分 + 内核消费 + 桌面列表），Limbo、真机 legacy、UEFI 同时受益 | 共用的那一层必须先落地，任何"只修 Limbo"的临时分支不做 |
| D3 | 低分辨率要不要放大 | **不强制**：默认仍 100%。只有 EDID 给出物理尺寸且 DPI > 200（手机/小屏）时才自动 150%，其余靠用户在 Settings 里手选 | 撤销原"≤720p 一律放大"的想法；1024×768 显示器保持 100% |
| D4 | 允许最终落到 16bpp | **接受**（M69 已支持）。排序仍 32 > 24 > 16 | 16bpp 下渐变有轻微色带，截图对比要按 565 量化后比 |

## 4. 工作项

### M70-1 引导期模式发现与选择（Legacy 为主）

- `stage2_64.S`：**不依赖 `4F00` 的 `VideoModePtr`**（SeaBIOS 把它指向自身缓冲区，实测读到的是重复模式号），改为对 `0x100..0x1FF` 逐个 `4F01`；只保留 `ModeAttributes & 0x0090 == 0x0090`（LFB + 图形）、bpp ∈ {16,24,32}、`640≤w≤2560`、`480≤h≤1440`、`PhysBasePtr≠0`，收集 `(mode, w, h, bpp, pitch, phys)`，候选上限 64 条。
- 排序策略（与 UEFI 统一成一份表，避免两套评分）：
  1. `resolution=WxH` 命中 → 直接用；
  2. EDID 首选 timing 命中且模式表里有 → 用；
  3. 否则按"面积不超过面板、32bpp 优先、16:9 优先、面积大优先"打分。
- 按排序逐个试设，失败继续下一个；全失败才走现有 7 档兜底。
- 结果写 `0x6000` 老字段（兼容现有内核）+ `0x6100` 模式表（沿用 UEFI 布局：count + 每项 8 字节 w/h，最多 16 项）。EDID 与 `HEPBOOT.CFG` 解析**尚未做**。
- `HEPBOOT.CFG`：解析 `resolution=WxH`、`bpp=32|24|16`，失败只告警不阻塞启动。
- 验收：
  - `-vga cirrus`（只有 16bpp 模式）→ 1024×768×16，串口打印完整模式表；
  - `-vga std` → 1920×1080×32；
  - `-vga vmware` → 能进桌面（不再卡在 640×480 文本）；
  - `resolution=1280x720` → 生效；写错值 → 告警并回退自动；
  - 模式表为空/全失败 → 仍能进 1024×768。

### M70-2 内核消费与运行时切换泛化

- `gfx64_init_from_bootloader()`：删掉"dispi 在就无条件 1920×1080"，改成"引导器给了模式就用引导器的；只有引导器没给、或引导器给的是 1024×768 且 dispi 能上更高时才用 dispi"（QEMU std 的 VBE 表只到 1024×768，不能直接丢掉 dispi 升级）。
- 新增 `display_mode_set` 后端抽象：`dispi`（QEMU，即时）/ `vbe_pmi`（真机 legacy，探测 `4F0A` 成功才注册）/ `none`（只读，切模式报"需重启"）。三个后端对外是同一个 `gfx64_switch_runtime_mode()`。
- `gfx64_dispi_apply()` 增加 bpp 参数，允许 16/24/32；应用后回读校验 bpp。
- 运行时模式表改为**探测**：dispi `XRES/YRES` 的 min/max 之间按候选列表过滤，得到真实可切集合，不再写死 4 档；`gfx64_runtime_mode_count/at` 的返回随之变化。
- 切换后重绑后台缓冲尺寸、通知桌面 `hpdesk_apply_screen_size()`（已有），失败回滚旧模式（已有逻辑保留）。
- 验收：
  - Settings 列出的模式数量随 dispi 能力变化；`cirrus` 下能切到 16bpp 且光标仍局部刷新（`present_region` 只转脏区）；
  - 切 16bpp → 32bpp 往返后截图像素与直接启动 32bpp 一致（按 565 量化口径比）；
  - 无 dispi 时模式列表为空，Settings 显示"固件模式（只读）"，不出现可点但无效的按钮。

### M70-3 桌面侧：真实模式列表 + 缩放策略

- Settings 显示页：按钮由 `gfx64_runtime_mode_at()` 动态生成（最多 6 个），UEFI 下保留固件模式列表做只读展示；删掉"需要 EDID（未检测到）"这句过时文案，改为显示 EDID 是否可用、物理尺寸（若有）。
- 自动缩放：基准保持 1920×1080，默认 100%，**不按分辨率强制放大**；只有 EDID 物理尺寸可用且 DPI > 200 时抬到 150%，其余由用户手选（100/125/150/200）。
- `/display.conf` 的 `resolution=` 在启动早期被读回，作为偏好传给引导器不可行（引导器先于文件系统），因此改为：**用户选择写 `HEPBOOT.CFG`（引导分区）+ `/display.conf` 各一份**，下次启动由引导器生效；`/display.conf` 只用于桌面侧提示与校验。
- 验收：
  - 1024×768 默认 100%：与 `v0.68.1` 布局一致；手选 150% 后顶栏、Dock、Settings 不重叠，布局审计 0 error；
  - EDID 报小屏（DPI>200）时自动 150%，窗口最小尺寸不越界；
  - 1920×1080 下仍是 100%，与 `v0.68.1` 截图 0 差异；
  - 改分辨率后重启保持；`/display.conf` 与 `HEPBOOT.CFG` 不一致时以引导器实际生效值为准并提示。

## 5. 验证矩阵

| 场景 | 期望 |
|---|---|
| QEMU `cirrus` 1024×768×16 | 进桌面，模式表 7 条（去重 4），缩放 100% |
| QEMU `std` 1920×1080×32 | 与 v0.68.1 基线像素一致 |
| QEMU `vmware` 640×480 | 能进桌面（当前进不去），缩放 100% 且不裁切 |
| QEMU `std` + `resolution=1280x720` | 启动即为 720p，缩放 100%（D3 不强制放大） |
| UEFI GOP（OVMF）多模式 | 模式表与固件一致，首选 FHD |
| Android Limbo + `cirrus` 16bpp | 进桌面；分辨率取宿主给的 1024×768（M70 不解决手机竖屏） |
| 无 EDID / EDID 伪造 | 不阻塞，回退模式表打分 |
| 128 MB 内存 | 1920×1080 双缓冲降级为单缓冲或降分辨率，不得 OOM |

## 6. 风险

- **帧缓冲地址越界**：VBE 模式表里可能有 >4 GB 的 LFB，实模式拿不到；实现时只接受 `phys < 4 GB`，其余跳过并记录。
- **dispi BAR 变化**：已有回滚，但切 bpp 后 BAR 一致性要重新验证。
- **模式表与真实能力不符**（Limbo 这类半吊子实现）：必须"设完回读校验"，不能只看表。
- **低分辨率放大后的布局回归**：150% 下逻辑画布只有 682×512（1024×768），部分窗口最小尺寸可能放不下，需要逐个过策略表。
- **两套引导器分叉**：评分逻辑必须抽成同一份数据/规则，否则 UEFI 与 Legacy 会给出不同答案。

## 7. 排期与版本

| 阶段 | 内容 | 出口 |
|---|---|---|
| M70-1 | Legacy 模式发现 + CFG + EDID | `gate.sh` PASS，4 个 QEMU 场景取证 |
| M70-2 | 内核消费 + 运行时表探测 + bpp 可切 | `gate.sh` + Settings 手动切模式取证 |
| M70-3 | 桌面列表 + 缩放策略 + 双写持久化 | 布局审计 3 种缩放 0 error，重启保持 |

三项都完成后再谈版本：按"含新功能 → minor"的规则应出 `0.69.0`，是否在 M70 出口发版由你定；中途不 bump。

## 8. 已确认与剩余问题

2026-12-10 用户确认：

1. 能即时切就做即时切，只有做不到时才退回重启；
2. 不设单点优先级，先做所有路径共用的那一层；
3. 低分辨率不强制放大，默认 100%。

剩余待定（不阻塞 M70-1）：

- 真机 VBE PMI 路径没有真机可验，是否接受"探测到才启用 + 失败回滚"的保守实现，并在发布说明里标注未实机验证？
- Settings 里"需重启生效"的提示文案，是放在按钮下方还是点完弹确认框？

## 9. 进度（2026-12-10 本轮）

已落地并验证：

1. **stage2 模式探测**（`tools/hepboot/x86_64/stage2_64.S`）
   - `vbe_build_candidates` 枚举 `0x100..0x1FF` 的 `4F01`，过滤 LFB + 图形 + 16/24/32bpp + 尺寸，最多 64 条；
   - `vbe_scan_and_pick` 按 `vbe_pref_tab`（1920×1080×32/24/16 → 1600×900 → 1366×768 → 1280×720 → 1024×768 → 800×600）逐档试设，全失败才走原 7 档兜底；
   - 候选表写 `0x6100`（count + w/h 对，最多 16 项）。
   - 顺带修了 `serial_puthex16` 的低半字节被字符覆盖 bug（此前所有 hex 诊断末位都打成 3）。
   - 实测：`-vga std` 候选 0x33 条、选中 1920×1080×32；`-vga cirrus` 候选 7 条、选中 1024×768×16，均能进桌面并截屏确认。
2. **内核消费**（`kernel/arch/x86_64/gfx64.c`）
   - 新增 `gfx64_load_boot_modes()`：读 `0x6100`，校验范围后去重、按面积降序，当前模式强制并入列表；
   - `gfx64_runtime_mode_count/at` 改为读这张表（无表才回退旧的 4 档）；`gfx64_switch_runtime_mode` 按表校验；
   - dispi 初始化仍固定 1920×1080（虚拟显示不受固件 VBE 表限制），不再用表里第一项，避免 `std` 掉到 1280×1024；
   - 实测：`std` 桌面 1920×1080，列表 `1920×1080 / 1600×1200 / 1280×1024 / 1152×864`；`cirrus` 桌面 1024×768，无 dispi 所以列表为空。
3. **门禁**：`tools/gate64.sh` 3 次里 2 次全 PASS（shell UP / shell SMP2 / desktop SMP2），1 次在早期初始化（APIC/NXE 附近）卡住；用已发布 `v0.68.1` 镜像同样跑 4 次，2 次出现同类卡住 → 判定为既有 `GATE-FLAKE-01` 的早期启动变体，与 M70 改动无关。`tools/gate.sh` 的 32 位步骤与布局审计均 PASS。

4. **M70-3 Settings 显示页**（`kernel/shared/desktop/hpdesk.c`、`gfx64.c`）
   - 分辨率按钮在无运行时后端时改从 `0x6100` 填充并去重（原来末位写死 `2048x1536`）；
   - 删掉"推荐：需要 EDID（当前未检测到）"，改为 `Current: <w>x<h> <bpp>bpp`（新增 `gfx64_present_bpp()`）；
   - `Firmware:` 行按 (w,h) 去重（cirrus 上原来印成 `640x480, 640x480, 800x600, 800x600`）；
   - 实测：std 上点 `1280x1024` **不重启**生效（串口 `[DISPLAY] live mode 1920x1080 -> 1280x1024 rc=0`，窗口与 Dock 重排）；cirrus 显示 `Reboot to apply; no runtime switch.`。证据见 `docs/status/evidence-m70-3-settings-2026-12-10/`。

5. **legacy "重启生效" 落地**（`hs_fat32.c`、`hpdesk.c`、`stage2_64.S`）
   - 无 ESP 时桌面把所选分辨率写 LBA32（`HPDM` + w/h），stage2 下次启动优先试设，
     失败回落偏好表；
   - 实测 cirrus：写 `1280x1024` → 重启 → `[M70] req picked=0500x0400x0010`，锁屏 1280×1024；
   - 锁屏版本号从硬编码 `0.63.0` 改为 `HEPU_OS_VERSION`；
   - 证据见 `docs/status/evidence-m70-2b-bootreq-2026-12-10/`。

6. **M70-4 32 位线收口**（`multiboot.c`、`vga_gfx.c`、`gfx_vbe.c`、`gfx64_compat.c`、`font32.c`、`init_sequence.c`、`stage2_64.S`）
   - 16bpp 不再判"不支持"；绘制缓冲固定 32bpp，`present` 逐行转到 32/24/16bpp
     （`gfx_out_bpp/gfx_out_pitch` + `gfx_present_rows`），`gfx_flip`/`vbe_present`
     共用；16bpp 混色与字体补 RGB565；
   - 引导器给了 VBE 模式时 `vga_gfx_init()` 必须接管（原来 `gfx_*` 停在
     320×200×8，24/16bpp 整屏横条纹）；
   - stage2 同一 (w,h) 优先 ≥24bpp，扫不到才放宽；
   - 实测：std 1920×1080×32、cirrus 1024×768×24 / 800×600×24 / 1280×1024×16
     四种配置 32 位桌面全部正常；gate64 3/3、布局审计与文档检查 0/0；
     证据 `docs/status/evidence-m70-4-32bit-display-2026-12-10/`。

7. **M70-5 EDID 探测与消费**（`stage2_64.S`、`hpdesk.c`、`audit_ui_layout.py`、`kernel.c`、`kernel_init.c`）
   - stage2 在 `4F00` 成功后用 `4F15` 探测 DDC 并读 128 字节 EDID，校验头与校验和，
     解析第一个 detailed timing 的首选时序与物理尺寸，写 `0x6200`（`HEDD` 块），串口打印
     `[M70] edid=WxH mm=WxH`；
   - 挑选顺序改为「LBA32 用户请求 → EDID 首选（先 ≥24bpp 再任意）→ 偏好表」，
     串口打印 `[M70] edid picked=WxHxBPP`；
   - UEFI 引导器（`hepboot_uefi.c`）先查 `EFI_EDID_ACTIVE_PROTOCOL`、再退 `EFI_EDID_DISCOVERED_PROTOCOL`，把同一布局写
     `0x6200`（无 EDID 先清零）；UEFI 的模式选择仍走 GOP 枚举 + 评分；
   - UEFI 的 `0x6100` 表改为"按面积保留前 16 + 写入前排序"（原来按枚举序截断，
     1920×1080 会被挤出）；内核 `gfx64_mode_list_count()` 在表满时丢最小一条再插入当前模式；
   - 桌面新增 `hs_edid_summary()` / `hs_edid_dpi()`；Settings Display 页新增
     `Monitor preferred: <w>x<h> <w>x<h>mm <dpi> DPI`（无 EDID 显示 `no EDID (100%)`）；
   - 自动缩放口径收敛为「默认 100%，仅 DPI>200 时 150%」，串口 `[SCALE] edid dpi=… -> …%`；
   - 顺带收口 32 位一处不一致：`kernel.c` 原来只接受 32bpp 引导模式，EDID/stage2 选中
     24bpp 时被丢掉，`vbe_*` 为空导致 `init_sequence` 退回 320×200×8，而 dispi 已把硬件
     切到 1920×1080×32，两边不一致就出现整屏重复条纹。现在 32 位接受 16/24/32bpp，
     且 dispi 成功后把引导模式记录同步成 dispi 实际模式，`vga_gfx_init()` 再跑一次同值；
   - 实测：`std` + EDID 默认 `edid=1024x768 260x195mm`、`picked=1024x768x24`、
     `dpi=100 -> 100%`，Settings 显示 `Monitor preferred: 1024x768 260x195mm 100 DPI`、
     `Current: 1920x1080 32bpp`；`-global VGA.edid=off` 无 EDID，回退偏好表
     `picked=1920x1080x32`，Settings 显示 `no EDID (100%)`；32 位 std 在 stage2 选
     1024×768×24 后仍正常 1920×1080 桌面；
   - 证据 `docs/status/evidence-m70-5-edid-2026-12-11/`。

8. **M70-6 显示请求可视化与清除**（`hs_fat32.c`、`hpdesk.c`，`0.69.0` 发布后提交）
   - `hs_boot_req_read()` / `hs_boot_req_clear()`：只对无 ESP 的 legacy 单镜像读写
     LBA32，避免碰 GPT 分区项；`HPDM` 校验失败即视为无请求；
   - Display 页读到请求时显示 `Saved request: WxH` 与 `Clear`，清除后提示
     `Saved request cleared; auto next boot.`，该行立即消失；
   - 实测：预置 1280×1024 请求 → 显示页出现该行；点 Clear → LBA32 全 0，
     重启串口只剩 `edid picked=0400x0300x0018`，回到自动路径；gate64 PASS，
     32 位桌面 1920×1080 正常；证据 `docs/status/evidence-m70-6-saved-request-2026-12-11/`。

9. **M70-7 4K 与大屏缓冲扩容**（`gfx64.c`、`stage2_64.S`、`hepboot_uefi.c`、`audit_ui_layout.py`）
   - 64 位后台缓冲从固定 8.3MB 上限改为按需增长：`back_buf_reserve_locked()` 按
     `max(1920*1080*4, w*h*4)` 分配，4K 首次分配 33MB；旧缓冲不释放，只向上增长；
   - 扩容时渲染目标跟随新缓冲，避免 4K 坐标写进旧 8.3MB 块；
   - `gfx64_switch_runtime_mode()` 切模式前先扩容，失败返回 `-5` 不切；切模式后只补
     `old_h*old_pitch..w*h*4` 的 LFB 页表映射；
   - stage2 VBE 候选上限放宽到 `3840x2160`；UEFI GOP 评分不再对 4K 扣分；
   - 32 位候选封顶 `1920x1080`，避免 4K 下 33MB 分配失败回退 8.3MB 越界；
   - 实测：2560×1440 启动缓冲 `0xE10` 页；3840×2160 启动缓冲 `0x1FA4` 页；
     1080p 启动后运行中切 4K `lfb map pages=0x17BB fail=0`、`live mode ... rc=0`，
     截图 3840×2160；64 位 gate64 PASS、32 位 1080p 桌面正常；
   - 边界：4K 需要 QEMU `vgamem_mb=64`；UEFI 4K GOP 无法在 OVMF 构造，未实测；
     32 位按设计不做 4K，候选封顶 1080p；
   - 证据 `docs/status/evidence-m70-7-4k-2026-12-11/`。

10. **M70-7c ESP HEPBOOT.CFG 请求可视化与清除**（`hpdesk.c`）
   - `hs_display_cfg_req_read()` 解析 ESP `HEPBOOT.CFG` 的 `resolution=WxH`；
   - `hs_display_cfg_clear()` 只删 `resolution=` 行，保留其他引导配置；
   - Display 页先读 LBA32 `HPDM`，没有再读 `HEPBOOT.CFG`，两者共用
     `Saved request: WxH` + `Clear`，按 `g_disp_req_src` 选择清除目标；
   - 实测：UEFI 预置 `resolution=1280x1024`，Display 显示请求，点 Clear 后行消失，
     串口 `[DISPLAY] HEPBOOT.CFG resolution cleared (44 bytes)`；
   - 证据 `docs/status/evidence-m70-7c-hepboot-cfg-2026-12-11/`。

未做（下一步）：

- `HEPBOOT.CFG` 的 `resolution=WxH` / `bpp=` 解析（UEFI 已有；legacy 现在走 LBA32，不再依赖该文件）；
- `display_mode_set` 后端抽象与 `vbe_pmi`（真机即时切换）；
- 真机 VBE PMI 运行时切模式（`4F0A`）需要实机验证；
- 低分辨率下的 UI scale 档位（默认 100%；无 EDID 不做自动放大）；4K 100% 下 UI 偏小，
  是否按分辨率增加档位待定；
- 32 位 4K 不做（候选已封顶 1080p）；若以后要支持，需先补运行期 VBE 设模式或可靠降级。
