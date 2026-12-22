---
title: "外部评估复查与整改路线（2026-12-21）"
status: active
updated: 2026-12-21
owner: planning
---
# 外部评估复查与整改路线（2026-12-21）

> 来源：外部 AI《赫普OS 评估与提意见·总册》（基准 `1e80cda`，12-21 12:29）。
> 复查基准：当前工作树 `80db1ff` + 未提交 G1 恢复修复（`hpdesk.c` / `desktop64.c` / `process64_full.c` / `syscall64_full.c` 等）。
> 结论：五条 Issue 的核心技术判断大多成立，但有 2 处事实/数据过期或错误；不能整册照单全收。
> 执行更新（2026-12-21）：P0-2 已提交 `6c2a23f`；P0-1 / P0-3 完成，结果与证据见
> `docs/status/P0_GUARDRAILS_2026-12-21.md`、`docs/status/evidence-p0-2026-12-21/`；
> P1-4 完成，结果见 `docs/status/P1_4_LICENSE_POLICY_2026-12-21.md`；
> P1-5 完成（提交 `4985fbe`），结果见 `docs/status/P1_5_TIMEZONE_LOCK_2026-12-21.md`。
> P1-6 完成，结果见 `docs/status/P1_6_STUB_LABELING_2026-12-21.md`。
> P2-7 完成，结果见 `docs/status/P2_7_COMPILE_GUARDS_2026-12-21.md`。
> P2-8 完成，结果见 `docs/status/P2_8_RENDER_SPLIT_2026-12-21.md`。

## 1. 逐条复查

| 条目 | 结论 | 复查证据 |
|---|---|---|
| Issue 1 锁屏 UTC +「点击解锁」文案两步 | **成立** | `hpdesk.c` 五处直接调 `rtc64_get_hours()`，`rtc64.c` 无时区；`l10n64.c:29,48` 文案为 `Click any action to unlock`；`hpdesk.c:9110-9117` 点击只做 `lock -> login`，还需 `Unlock` 按钮（:9251）或回车（:11698） |
| Issue 2 32 位 `ai/enterprise/distributed` 假成功 | **成立（仅 32 位）** | `kernel/sched/ai.c:67` 打 `AI subsystem init done`，`ai_load_model` 丢弃 `path` 直接置 `loaded=1`（:74-88）；`enterprise.c:31` 只置本地策略/标志；`distributed.c:27-30` 直接 join 四个不存在节点，`status=NODE_STATUS_READY` |
| Issue 3 LICENSE / 开源政策 | **核心成立，部分论据错误** | `LICENSE` 仅 62 行、无 GPLv3 全文；四条附加条款与「见 `docs/OPEN_SOURCE_POLICY.md`」路径错误（实际 `docs/security/`）；政策 URL 写 `hepu-os/hepu-os`、日期 `2026-08-21` 早于首提交。**但**外部 AI 称 `kernel/hal/`、`services/privacy-vault/`、`services/graphics-server/`、`hug-sdk/`「多数不存在」不实：四个目录均在，合计约 2,394 行；闭源服务端/模型权重无法由仓库核实 |
| Issue 4 测试未接门禁 | **主体成立，但「634/0 失败」已不成立** | 59 个 kunit 文件、51 个 `_register()`；64 位 Makefile 只编 6 个、`shell64.c` 只注册 4 个；CI 原无 `kunit`/`ktest`，`qemu_smoke.py` 只拦 `PANIC-`/`System halted`；`make -C user ... || true` 原仍在。复查基线实跑 32 位 `build_v250/kernel.elf`（`hepu.kunit=1`）：**56 套件 / 634 用例，627 通过、1 失败、6 跳过，`[KTEST] RESULT: FAIL`**，失败项为 `kunit_syscall.c:35` 的 `SYS_MAX <= 256` 过期断言（`syscall.h:209` 已是 `SYS_MAX 259`）。恒真断言样本已确认（如 `kunit_syscall_deep.c:66-71`）。**P0-3 执行后**：修复过期/恒真断言后复跑 **629 通过 / 0 失败 / 6 跳过 / ALL PASS**，已接 CI 32 位 KUnit 步骤（见执行结果文档） |
| Issue 5a LBA 漂移 / 内核体积无护栏 | **成立，且体积更紧** | `make_hybrid_img.sh:13` 写 `KERNEL64_LBA=2000`，Stage2 硬盘分支读 `1800`；`build_hybrid_iso.py:29-30` 写 `100/500`，Stage2 CD 分支读 `500/1200`；`stage2_64.S:1941` 日志化石 `LBA 500`；`make_single_img64.sh` 对 64 位内核无大小校验。当前内核 `1,373,440` / 上限 `1,441,792` = **95.26%**，余量 **68,352 字节**（比外部评估时的 94.3% / 81,792 更紧） |
| Issue 5b 证据日志缺失 | **不成立（但复查表述曾出错）** | `docs/status/evidence-m5-xash-2026-12-21/serial_xash_de_dust_2g.log` 本地存在 109,690 字节（108K），`M5_01` 引用有效；**但此前被 `.gitignore:72 *.log` 忽略，`git ls-files` 无记录**，本计划最初写成「已在仓库」不准确。本轮已 `git add -f` 纳入版本库，并保留 `check_docs.py` 引用存在性检查 |

> P0-1 执行补充：除布局常量与体积护栏外，实际修复了 CD 启动三处问题（El Torito `boot_load_size` 32→64、CD 模式跳过硬盘专用 LBA32/LBA33 配置读、ISO 内核按 2048B 扇区写入），并发现 hybrid 镜像原 `ESP_START_MB=2` 覆盖 64/32 位内核尾部（改为 6MiB 并加不重叠断言）。hybrid BIOS 启动现已到达桌面；ISO CD 启动可进入 64 位内核，但 ISO 未内置 ext2，仅算引导链验证。

**另：外部评估的进度预判已过期。** `80db1ff` 已落 G0 会话脚本与真实 `hepkg`（`tools/hug/hug.c`，旧 `user/apps/hpkg/hpkg.c` 已删除）；G1「桌面启动器 → CS 1.6 主菜单 → 退出 → 桌面恢复」已实测通过（trace + 恢复截图 768/768 采样非黑）。

## 2. 整改路线（按性价比，不打断主功能线）

### 第一批 P0：立刻做，避免踩坑/回退（约 1 天）

1. **打包常量收敛 + 内核大小护栏**
   - `make_hybrid_img.sh` 的 `KERNEL64_LBA` 改 1800；`build_hybrid_iso.py` 的 CD 常量改 500/1200（或先标未验证并退出）。
   - 新增一个唯一布局来源（`tools/boot_layout.env` 或从 Stage2 源码校验），打包脚本启动时断言一致。
   - Stage2 读入首块后检查内核头签名，失败打印 `[Stage2] no kernel at LBAx` 并停住；修正 `msg_load_32bit` 的 `LBA 500` 日志。
   - `make_single_img64.sh` 增加 64 位内核 `<= 44*64*512` 硬失败；`make_hybrid_img.sh` 同样加。
   - DoD：错误 LBA 脚本被断言拦下；`make_single_img64.sh` 正常产物冒烟通过；hybrid 镜像能过 `LM>` 进入内核日志。

2. **冻结当前 G1 修复并补状态文档**
   - 先把未提交的 G1 会话恢复修复、`hepu-rm`、脚本改动整理成一次提交（状态文档 + 证据目录），再动打包/测试。

3. **测试基线先修红，再接 CI**
   - 修 `kunit_syscall.c:35`：改成与 `syscall.h` 一致的不变式（如 `SYS_MAX >= 200 && SYS_MAX < 512`），避免固定 FAIL。
   - 清理 26 条 `uint32_t >= 0` 恒真断言（改用 `!= 0xFFFFFFFF` / errno 或删除）。
   - CI 增加 32 位 kunit 步骤（`qemu-system-i386 -kernel build_v250/kernel.elf -m 256 -smp 1 -append "hepu.kunit=1" -serial file:...`，grep `RESULT: ALL PASS`），并把 `KUNIT-FAIL` / `cases_failed=` 非 0 纳入 `qemu_smoke.py` 失败条件。
   - 之后再做 64 位套件扩容（59→6→4 的注册表），不在本次一步到位；可先加 `readdir` 200 项目录用例。
   - 去掉 `make -C user ... || true`（先确认干净工作树 0 error）。

### 第二批 P1：半天到一天，对外与首屏

4. **LICENSE 与政策文档对齐（约 1 小时）**
   - `LICENSE` 换标准 GPLv3 全文；附加条款移出（商标→`TRADEMARK.md`；来源标注→`NOTICE`/请求措辞；「不得移除隐私沙盒」改为技术措施或删除，不能写成使用限制）。
   - 修 `docs/security/OPEN_SOURCE_POLICY.md` 的仓库 URL、生效日期，并把已存在的组件与「规划中」分开标注；保留 `kernel/hal` 等真实路径，不要按外部 AI 的错误说法删。
   - 保留/扩展 `tools/check_docs.py` 的路径存在性检查。

5. **锁屏时区与文案**
   - `system.conf` 增 `utc_offset_min=480`（默认 +8），封装 `rtc64_local_*()`；内部时间戳/日志/HTTP 保持 UTC，仅 UI 展示换算。
   - 首启无密码时单击直接解锁，或把文案改为 `Click to sign in`（二选一，先做文案零风险方案再评估体验）。
   - 加冒烟断言：锁屏时间 == UTC+偏移；无密码首启点击后到达桌面。

### 第二批 P1/P2：账本诚实

6. **32 位桩模块标注**
   - `kernel/sched/ai.c`、`enterprise.c`、`distributed.c` 文件头加 `STUB`，`init done` 改 `STUB ... not implemented`；`ai_load_model`/`dist_cluster_join` 返回 `ENOTSUP` 或明确不置 `READY`（选最小改动：先只改日志+文件头，不碰调用方）。
   - 只影响 32 位内核，64 位不编这三个文件。

### 第三批 P2：结构债（主线稳定后再做）

7. **编译护栏**：打开 `-Wimplicit-function-declaration`（先修 64 位约 14 处）；syscall 号唯一性编译期断言；`KUNIT_MAX_SUITES` 溢出硬失败；应用映射三张表收成一张 X-macro。
8. **`hpdesk_render` 拆分**：按顶栏/窗口区/Dock/通知/壁纸/光标拆成子函数，保持行为不变；作为后续桌面迁出 ring0 的前置，不改变当前 G1/G2 主线。
9. **桌面出核**：长期方向，待 I2/I3 安装链路稳定后另立计划，不在本批动。

## 3. 建议执行顺序

P0-2（提交 G1 现状）→ P0-1（LBA/体积护栏）→ P0-3（修 kunit 红 + CI 接线）→ P1-4（LICENSE/政策）→ P1-5（锁屏）→ P1-6（32 位桩标注）→ P2-7/8。主线 G2（鼠标视角、New Game/de_dust 首帧、退出键鼠不串桌面）与 I2（CS 迁 `/data/apps/cs16`）仍排在功能开发首位，上述护栏项每次只插一个小边界，不并行开大重构。

## 5. P1-4 执行结果（2026-12-21）

已完成：`LICENSE` 换标准 GPLv3 全文；附加条款拆分为 `TRADEMARK.md` / `NOTICE` 并去除许可限制；
`docs/security/OPEN_SOURCE_POLICY.md` 修正仓库 URL、生效日期、真实组件/原型状态与商业授权表述；
同步代码文案、架构文档与 `tools/check_docs.py` 路径/许可证检查。验证与限制详见
`docs/status/P1_4_LICENSE_POLICY_2026-12-21.md`。

## 6. P1-5 执行结果（2026-12-21）

已完成：`system.conf` 增 `utc_offset_min=480`（默认 +8，兼容 `tz_min`）；新增 `hepu_localtime.h`
与 `rtc64_local_*()` 32/64 位本地时间 API，内部时间戳/日志/TLS/HTTP 保持 UTC，仅桌面、锁屏、
通知、灵动岛 UI 展示换算；锁屏无账户首启单击/按键直达桌面，已配置账户仍进登录页并改为
`Click to sign in`（中文“点击登录”；无密码中文“点击进入桌面”）；`tools/ci/test_localtime.c`
与 `tools/ci/p1_5_timezone_smoke.py` 两个测试已接入 CI。本地验证：64 位构建与布局检查通过、
32 位 KUnit 629 通过 0 失败、host 自测 4/4、P1-5 冒烟两场景 PASS、既有 QEMU 冒烟 PASS，
截图/串口证据见 `docs/status/evidence-p1-5-2026-12-21/`，状态文档见
`docs/status/P1_5_TIMEZONE_LOCK_2026-12-21.md`。限制：中文 UI 未截图验证（仅确认点阵字形
覆盖）；CI 新步骤后续已在在线 run `50770062793`（head `fd3d2a1`）实际通过。


## 7. P1-6 执行结果（2026-12-21）

已完成：`kernel/sched/ai.c`、`enterprise.c`、`distributed.c` 文件头加 `STUB / 桩模块（仅 32 位）`
标注；三个 init 日志改为 `STUB: ... not implemented`（同时输出 COM1 串口）；`ai_load_model()`
与 `dist_cluster_join()` 返回 `-95`（`-ENOTSUP`），不再伪造 `loaded=1` 或 `NODE_STATUS_READY`，
`model_count` / `node_count` / `ready_nodes` 保持 0；调用方未改。验证：32 位 `make -j2` 成功、
正常启动串口实测 STUB 日志、32 位 KUnit 56 套件 / 629 通过 / 0 失败 / 6 跳过。证据见
`docs/status/evidence-p1-6-2026-12-21/`，状态文档见 `docs/status/P1_6_STUB_LABELING_2026-12-21.md`。
顺带修复 32 位干净 CI 构建的三类基线问题（并行目录/默认目标、`-std=gnu11`、`inl`/`outl`
端口 `dx` 约束）；在线 CI run `50770062793`（head `fd3d2a1`）全部步骤 success。

## 8. P2-7 执行结果（2026-12-21）

已完成：64 位内核启用 `-Werror=implicit-function-declaration` 与 `-Werror=override-init`，
清零 50 条隐式声明告警，并修复 `tls_handshake.c` 调用不存在的 `hmac()` 导致的未定义符号
（改为 `hmac_compute()` 并校验 Finished 长度）；新增 `syscall_num_check.h` 编译期指定初始化
唯一性断言（173 native + 125 别名）与 `tools/check_syscall_unique.py` 同步闸门，顺带清理
`compat_gate.c` 的 `linux_map[55]`/`[53]` 重复表项；`KUNIT_MAX_SUITES` 溢出改为计数 +
双路日志 + `kunit_run_all()` 返回 `-1`；`hpdesk.h` 以 `HEPU_APP_LIST(X)` 收拢应用枚举/元数据/
布局/Dock/图标/标题，`audit_ui_layout.py` 改解析 X-macro。验证：64 位全量重建 0 error、
无 `U` 符号、布局 OK（余量 64,576 字节）；32 位 `make -j2` 成功、KUnit 56 套件 / 629 通过 /
0 失败 / 6 跳过；宿主桩 65 套件溢出返回 `-1`；64 位镜像打包 + QEMU 冒烟 + P1-5 锁屏/桌面冒烟
PASS。限制：未跑 64 位全量 KUnit、未在 QEMU 内实际注册 65 套件，`store` 仍为独立占位窗口
（不再打开 About），About 图标统一为 `hs_ico_person` 未做逐像素截图对比；推送后在线 CI run `50778350217`
（head `08f31d5`）为 `completed/success`（16/16 步骤成功）。证据见
`docs/status/evidence-p2-7-2026-12-21/`，状态文档见
`docs/status/P2_7_COMPILE_GUARDS_2026-12-21.md`。

## 9. P2-8 执行结果（2026-12-21）

已完成：`kernel/shared/desktop/hpdesk.c` 按帧阶段/窗口视觉区做纯代码搬移拆分：
`hpdesk_render_inner` 388→38 行（拆出首帧/UI tick/锁屏分钟/全屏 overlay/跳帧/光标局部/脏区局部/
锁屏登录/壁纸/面板/窗口/控制中心/USB/状态采样/驱动检查/桌面浮层/全量内容/present 等 helper）；
`hpdesk_render` 152→18 行（拆出 32 位准备、屏保早退、帧间隔环、trace enter/exit、性能累计与报告）；
`hs_window_render_all` 310→94 行（拆出 surface 复用/起始/标题栏/边框/标题/内容合成 helper）。
调用顺序、脏区规则、计时口径与日志格式保持不变；`g_render_perf` 仅把原函数内静态变量收进文件内结构体。
验证：64 位 `make -C kernel/arch/x86_64 -B -j4` 0 error/0 implicit、无 `U` 符号、布局 OK
（1,377,280/1,441,792 字节，95.53%，余量 64,512）；32 位 `make -B -j2` 成功、KUnit 56 套件 /
629 通过 / 0 失败 / 6 跳过；64 位镜像打包 + QEMU 冒烟 + P1-5 锁屏/桌面冒烟 PASS；
最终桌面 1024×768 截图抽查顶栏/胶囊/Settings 窗口/天气卡/Dock 均正常。限制：未做拆分前后
逐像素截图 diff（仅源码对照 + 构建/KUnit/QEMU 冒烟 + 截图抽查）；未跑 64 位全量 KUnit；
32 位未做图形截图回归；既有 `hs_sidebar_render` 约 204 行未在本项动。推送后在线 CI run `50785146411`
（head `15c814f`）为 `completed/success`（14 个功能步骤 + 收尾步骤全部成功）。证据见
`docs/status/evidence-p2-8-2026-12-21/`，状态文档见
`docs/status/P2_8_RENDER_SPLIT_2026-12-21.md`。后续第 9 条桌面出核另立计划。
