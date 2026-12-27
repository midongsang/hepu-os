---
title: "hpdesk 能力迁入 S3e-2：受控联网天气后端 + 桌面天气卡/侧栏预报"
status: active
sys_version: 0.69.1
updated: 2026-12-27
owner: status
source_of_truth: docs/planning/DESKTOP_APPEARANCE_MIGRATION_2026-12-26.md
---
# hpdesk 迁入 S3e-2：联网天气（2026-12-27）

> 范围：64 位 ring3 唯一默认桌面 `/bin/udesk64.elf`（`desk_shell`）的桌面天气卡与左侧栏 Weather 页，以及配套的受控内核天气拉取 ABI 和非驻留 worker `/bin/weatherd.elf`。承接 S3e-1；不合并 32/64 内核，`hpdesk.c` 保留为基线。本切片只做联网天气与离线/失败回退；hpdesk 悬停展开式图标 Dock、面板毛玻璃/阴影精修与其余组件仍留 S3e 后续。

## 1. 内核受控天气 ABI

- 新增 `kernel/include/hepu_weather.h`：`HEPU_WEATHER_ABI=1`、`HEPU_WEATHER_CMD_FETCH=1`、`HEPU_WEATHER_BODY_MAX=8192`，固定数据源 `http://t.weather.itboy.net/api/weather/city/101250601`（常德）。
- `kernel/include/syscall.h`：`SYS_WEATHER_FETCH=268`，`SYS_MAX=269`；`kernel/arch/x86_64/syscall_num_check.h` 补 `[SYS_WEATHER_FETCH]=1`。
- `kernel/arch/x86_64/syscall64_full.c` 新增 `wrap_weather_fetch` 并挂表：
  - 仅当前可执行文件为 `/bin/weatherd.elf` 的进程可调用；不允许调用方指定 URL 或 Host，不暴露通用 HTTP socket 给桌面。
  - 校验用户输出缓冲区与长度（1..8192）；无 IPv4 lease 直接返回 `-2`；使用内核 `http64_get_timeout`，超时钳制 1..8 秒（worker 传 3 秒）；非 2xx 返回 `-4`，空 body 返回 `-5`；成功 `copy_to_user` 并返回正文长度。
  - 串口打印 `[WEATHER] fetch ok: N body bytes` 或失败原因；权限拒绝/参数错误返回 `-1`。
- 固定 URL 与纯 HTTP 是本切片受控范围；HTTPS/TLS 天气源不在本次改动内，未伪装为已支持。

## 2. 非驻留 worker `/bin/weatherd.elf`

- 新增 `user/apps/weatherd/weatherd.c`，单次运行后退出，无常驻循环；`user/Makefile` 加入 `weatherd.elf` 目标，`tools/make_single_img64.sh` 两处 rootfs 写入段加入 `/bin/weatherd.elf`。
- 调用 `SYS_WEATHER_FETCH` 拉取正文，解析 JSON 的 `status=200`、`city`、`wendu`、`shidu`、`type`（当日/次日）以及 `high/low` 中的整数温度，输出单行 UTF-8 安全字段。
- 成功：原子写（临时文件 + `fsync` + `rename`）`/data/k2_weather`（`ver=1 ok=1 city/temp/desc/shidu/today_lo/today_hi/today_type/tmr_lo/tmr_hi/tmr_type/fetched/end=1`），再写 `/data/k2_weather.state`（`ver=1 ok=1 attempt=<unix> reason=ok end=1`）；串口 `[WEATHERD] ok city=常德市 temp=8.3 desc=晴 today=1~12 tomorrow=3~14`。
- 失败：不覆盖旧 `/data/k2_weather`，只写 state `ok=0 reason=http_failed|no_ip|... end=1`，如实打印 `[WEATHERD] fetch rc=<负值>` 与 `[WEATHERD] failed reason=...`，以非零退出。

## 3. desk_shell 联网刷新与界面

- **刷新策略**（`weather_info_t g_weather`、`weather_poll()`、`weather_poll_worker(ticks)`）：启动即读盘并每 16 tick 轮询 `/data/k2_weather(.state)`，变化置重绘；无链路（`net_link!=1`）不拉起 worker；首次 tick≥200 且链路 up 时拉起 `/bin/weatherd.elf`；数据新鲜且上次成功时按 `WEATHER_OK_TICKS=60000`（主循环约 100 Hz，约 10 分钟）再次刷新，其余（失败/陈旧/无数据）按 `WEATHER_RETRY_TICKS=6000`（约 60 秒）重试。
- **桌面天气卡**（仍受 Panels `WEATHER CARD` 开关控制）：
  - 在线且新鲜：`8.3°C 晴`，副行 `1~12°C  41%`，底部 `Change`；
  - 有旧数据但刷新失败：保留旧数据并显示 `Stale - retrying`；
  - 链路 up 但无数据/失败：`Weather N/A` / `Service unreachable`；
  - 无链路：`No network` / `Offline - tap card`；
  - 尚未尝试：`Weather N/A` / `Updating...`；不显示假温度。
- **侧栏 Weather 页**（compact/full 两档，点击桌面天气卡或侧栏 Weather 页签进入）：主行温度与描述、副行 `常德市 · 41%`、`Today` / `Tomorrow` 行（标签左对齐、值右对齐避免重叠），full 模式 footer `Live forecast` 与服务状态，compact 仅在新鲜时显示 `Live forecast`；离线显示 `No network / Connect to update forecast / Today -- C / Tomorrow -- C / Hourly data unavailable offline / Weather service offline`；失败无数据 `Service unreachable`；旧数据 `Stale data - retrying` + `Service unreachable`。
- 中文化：`ui_lang_catalog.h` 617 条（新增 `Today`、`Tomorrow`、`Updating...`、`Service unreachable`、`Stale - retrying`、`Stale data - retrying`、`Live forecast`、`Weather service connected` 及 offline/updating/unreachable 词条），整表按英文 UTF-8 排序；中文 200% 实测无重叠/裁切。
- 验收中修复：Today/Tomorrow 右对齐（旧固定 x 使 Tomorrow 与值重叠）、compact/full 旧数据/失败副文案重复、compact 新鲜时补 `Live forecast`、weatherd 负 rc 日志曾打印 0、`weather_parse_data` 重复读文件。

## 4. QEMU 验证（1024×768，SMP2，最终源码重建镜像）

最终源码 `make -C user -j4` rc=0、0 warning；`make -C kernel/arch/x86_64 -j4` rc=0（仅既有 warning）；`tools/make_single_img64.sh` rc=0（`build-user.txt`、`build-kernel64.txt`、`build-image.txt`）。测试镜像 `skip_oobe=1`；200% 中文镜像预置 `/data/k2_uiscale=200` 与 `/lang.conf=zh`。

| 场景 | 结果 | 证据 |
|---|---|---|
| 在线英文（`-nic user,model=e1000`） | DHCP `10.0.2.15` / DNS `10.0.2.3`；worker `tick=200 interval=6000`；`[WEATHER] fetch ok: 3989 body bytes`；解析 `常德市 8.3 晴 today=1~12 tomorrow=3~14`；桌面卡 `8.3°C 晴 / 1~12°C 41%`，侧栏 Today/Tomorrow 与服务状态正常 | `01-desktop-en-online.png`、`02-sidebar-en-online.png`、`online-serial.txt` |
| 在线 200% 中文 | 桌面天气卡 `天气 / 8.3°C 晴 / 1~12°C 41%`；侧栏 `天气 / 8.3°C 晴 / 常德市 · 41% / 今天 1~12°C 晴 / 明天 3~14°C 多云 / 实时预报`，无重叠裁切 | `03-desktop-200zh-online.png`、`04-sidebar-200zh-online.png`、`zh200-serial.txt` |
| 断网（`-nic none`） | 无 DHCP/无 worker 拉起；桌面卡 `No network / Offline - tap card`；侧栏 `No network / Connect to update forecast / Today -- C / Tomorrow -- C / Hourly data unavailable offline / Weather service offline` | `05-desktop-en-offline.png`、`06-sidebar-en-offline.png`、`offline-serial.txt`（24 行，无 weather worker/无 fetch） |
| 链路 up 但外网不可达（`restrict=on`） | DHCP 有 IP、DNS `0.0.0.0`；worker `tick=200 interval=6000` → `[WEATHER] fetch failed: http rc<0` → `[WEATHERD] fetch rc=-3` → `failed reason=http_failed`；`weather data=none state=fail`；桌面卡 `Weather N/A / Service unreachable`，侧栏同步 | `07-desktop-en-unreachable.png`、`08-sidebar-en-unreachable.png`、`unreachable-serial.txt` |
| 旧数据回退（预置旧 `/data/k2_weather` + state ok=1，`restrict=on`） | 启动读旧数据 `6.5 / 多云 / 2~9 / 1~8 / 小雨 fetched=1798300000`；worker 失败只改 state=fail、保留旧数据；桌面卡 `6.5°C 多云 / Stale - retrying`，侧栏 `Stale data - retrying` + `Today 2~9°C 多云 / Tomorrow 1~8°C 小雨 / Service unreachable` | `09-desktop-en-stale.png`、`10-sidebar-en-stale.png`、`stale-serial.txt` |
| 失败后 60 秒重试 | restrict 连续运行约 94 秒：`weather worker requested tick=200 interval=6000` → 失败 → `weather worker requested tick=6200 interval=6000` → 再次失败，证明 60 秒（6000 tick）重试；截图仍为 `Weather N/A / Service unreachable` | `retry-60s.txt`、`11-desktop-en-unreachable-after-retry.png` |
| 权限负向探针 | 用临时探针替换 `/bin/logd.elf`（非 weatherd 调用 `SYS_WEATHER_FETCH`）：串口 3 次 `[NEG-WEATHER] caller=/bin/logd.elf rc=-1`，同一镜像内 `/bin/weatherd.elf` 仍 `fetch ok: 3989 body bytes`，证明仅 weatherd 放行 | `neg-weather-perm.txt`、`neg_weather.c`、`probe_neg.py` |
| 门禁（最终源码镜像） | `gate64.py --mode shell --smp 2` PASS；`gate64.py --mode desktop --smp 2` PASS | `gate64-shell-smp2.txt`、`gate64-desktop-smp2.txt` |
| 异常 | 7 组 QEMU 串口 0 `PANIC/EXCEPTION/STACK SMASH`（online/zh200/offline/unreachable/stale/retry/neg 逐份 grep 为 0）；构建无新增 warning | 全部 `*.txt` 与本轮 grep |

- 证据目录：`docs/status/evidence-hpdesk-shell-s3e2-2026-12-27/`（11 张截图 + 16 份日志/探针脚本/清单，共 27 文件）。
- 展示图：`docs/assets/desktop-s3e2-weather-online-2026-12-27.png`、`desktop-s3e2-weather-sidebar-2026-12-27.png`、`desktop-s3e2-weather-200zh-2026-12-27.png`、`desktop-s3e2-weather-offline-2026-12-27.png`、`desktop-s3e2-weather-unreachable-2026-12-27.png`、`desktop-s3e2-weather-stale-2026-12-27.png`。

## 5. 边界与下一步

- **S3e 尚未完成部分（不写成已完成）**：hpdesk `hs_dir_dock` 悬停展开图标 Dock/宽高配置（当前 `TASKBAR / DOCK` 只是窗口任务条显隐）；面板毛玻璃/阴影精修；桌面组件 Clock/Volume/Network/Custom 与面板内嵌小部件布局未迁。
- 天气源固定为单一 HTTP 城市接口（常德），未做城市切换/多源/HTTPS；网络失败保留旧数据并明确标 stale，不阻塞桌面主循环。

- 既有 P2 保持：`OPEN-DESK-SKIN-01`、`OPEN-DESK-PARITY-01`、`OPEN-DESK-PID-01`、`OPEN-DESK-TINY-REFLOW-01`、`OPEN-DESK-S3A-BACKEND-01`、`OPEN-DESK-FILETIME-01`、`OPEN-DESK-TZ-01`、`OPEN-DESK-WHEEL-01`、`OPEN-DESK-I18N-01`、`OPEN-D2-X11-01`、`OPEN-DEV-HUG3-01`、`OPEN-FS-INODE-ATTR-01`；Services & Startup 仍 `PENDING BACKEND`；USB 真 U 盘挂载未验。
- 下一步：S3e-3 hpdesk 悬停展开式图标 Dock（含宽高配置）与面板毛玻璃/阴影精修 → S4 收口（命名与旧 `hpdesk.c` 处置需用户确认）。
