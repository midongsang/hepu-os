---
title: "轻量浏览器 Dillo 支持路线与优先级（2026-12-18）"
status: active
updated: 2026-12-18
owner: planning
---
# 轻量浏览器 Dillo 支持路线与优先级（2026-12-18）

> 状态：规划，未启动执行。主线仍为 `M5-00 steamcmd` → `xash3d CS 1.6`。
> 结论：采用上游 **Dillo 3.2.0**（FLTK 1.3 + X11），不做融合、不自研引擎；浏览器作为 B 线插入项，不抢占 A 主线。
> 参考事实：Dillo 官方安装文档要求 FLTK 1.3、OpenSSL 1.1/3、zlib、libpng、libjpeg（可选 webp/brotli）；建议配置 `--disable-threaded-dns` 规避 OpenSSL 线程问题。

## 1. 当前系统已具备 / 缺口

已具备：
- amd64 Xorg 21.1.7 on fbdev + evdev，X11 客户端窗口、键盘、鼠标、XTEST 链路已实测（M2-07）。
- GLX / Mesa 已可用（M2-08），但 Dillo 不需要 GL。
- 64 位 glibc 2.35 运行时、epoll/futex/pipe/fork/exec/socketpair/sendmsg 等 Linux ABI 路径已有基础。
- 内核侧 IPv4/IPv6、DHCP、DNS、TCP/UDP 已收口（2026-12-18）；Dillo 走用户态 glibc socket，仍需单独验收真实网卡路径。
- rootfs 已有：`libX11`、`libXext`、`libXrender`、`libXpm`、`libpng16`、`libfreetype6`、`zlib`、`brotli`、OpenSSL 3（`libssl/libcrypto`）。

缺口 / 待确认：
- 无 FLTK 1.3（库与头文件均无）；需要取得并构建/打包，按最小功能裁剪。
- 无 `libXft`、`fontconfig`、`libjpeg`；中文显示还需要 TTF 字体（CJK）+ `fc-cache`。
- 无 Dillo 3.2.0、未铺 `dpid` / DPI 插件程序。
- rootfs 未发现系统 CA 证书束（`/etc/ssl/certs` 为空）；HTTPS 需要补齐。
- Dillo 是 64 位 Linux 动态 ELF，需验证 glibc `getaddrinfo`、`/etc/resolv.conf`、OpenSSL 证书校验和 socket 真实 e1000 路径。
- Xft 依赖 Xorg Render 扩展与字体渲染链（FreeType/fontconfig），尚未跑过任何 Xft 客户端。

## 2. 优先级（相对现有路线）

| 级别 | 内容 | 规则 |
|---|---|---|
| **A 主线 P0** | `M5-00 steamcmd` → `xash3d CS 1.6` | 不变，优先占用整块开发时间 |
| **B 浏览器 P1** | Dillo 支持（本文路线） | 仅在主线等待下载/构建时做 B0，或 A5 可玩后集中做；每项必须有 QEMU 串口/截图证据 |
| **C 可选 P2** | w3m/ELinks 终端备胎、桌面图标/默认浏览器集成 | B 线可用后再做 |
| **D 不做 P3** | JS 引擎、视频、现代 SPA、Chromium/QtWebEngine/WebKitGTK/Gecko、多引擎融合、自研浏览器 | 冻结，不投入 |

若用户明确要求“先要浏览器、不先做 CS”，则只按下面 **P0 四关** 执行，预计 3–5 天；通过后再决定是否投入 P1。

## 3. 执行路线与验收门

### P0：系统支持的最小闭环（必须全过）

| 顺序 | 任务 | 具体动作 | 验收（DoD） | 预估 |
|---|---|---|---|---|
| **B0-1** | 构建/依赖闭环 | 新增可复现脚本（参考 `tools/fetch_xorg_amd64.py`）：固定并下载 Dillo 3.2.0、FLTK 1.3.x、libXft、fontconfig、libjpeg（以及必需头文件/开发包）；用宿主 glibc 2.35 对齐 rootfs；产物铺入 `rootsrc` 并记 sha256 | 脚本可重复执行；`dillo --version`（或等价）能在 HepuOS shell 启动；镜像依赖可追溯 | 0.5–1 天 |
| **B0-2** | FLTK/X11 冒烟 | 编译最小 FLTK 1.3 测试程序（窗口 + 画文字 + 键盘/鼠标事件 + 退出）；FLTK 配置按需裁剪（X11 + Xft/fontconfig，关 GL/非必需扩展）；Dillo 加 `--disable-threaded-dns` | 真实 QEMU + Xorg 下窗口出现、可接收键鼠、正常退出；串口无 PANIC/ENOSYS；截图归档 | 0.5–1 天 |
| **B0-3** | Dillo 本地渲染 | `DISPLAY=:0 dillo file:///...` 打开本地 HTML（标题/段落/链接/图片）；确认 dpid/DPI 或本地文件路径可走通 | 页面渲染、滚动、点击链接、返回、关闭均正常；不崩、不挂死 | 1 天 |
| **B0-4** | DNS + HTTP + HTTPS | 启动本地测试 HTTP 服务（10.0.2.2:8099）与 HTTPS 测试服务；补齐 CA 束；验证 `getaddrinfo`、TCP、OpenSSL 证书校验；失败则回退单线程 DNS/最小 TLS 配置 | HTTP 200 页面可见；HTTPS 测试页 200；无证书/域名错误；证据归档 `docs/status/evidence-dillo-.../` | 1–2 天 |

**P0 通过口径**：在 HepuOS 的 QEMU 镜像里能启动 Xorg + Dillo，打开本地页面和至少一个 HTTP、一个 HTTPS 页面，键鼠可操作并能正常退出。仅“宿主能编译”不算通过。

### P1：达到日常可用（P0 后）

1. **中文显示**：铺 CJK 字体（优先复用/精简单字体）+ fontconfig 缓存；验证 UTF-8 中文页面不全为方框。
2. **Dillo 功能收口**：地址栏输入、前进/后退、刷新、标签/窗口、书签、查找、缩放；下载走 `dpid` 落到用户目录（确认 `/home`/`/tmp` 权限）。
3. **启动集成**：提供 shell/桌面启动方式（先 `Xorg :0` + `DISPLAY=:0 dillo <url>`，后续再接桌面图标/默认浏览器）；不支持 Xorg 时给出清晰提示。
4. **稳定性与性能基线**：记录启动时间、RSS、1024×768 TCG 下滚动/翻页响应；无 Xorg 忙等占满 CPU。
5. **回归门禁**：加一个 QEMU 探针脚本和截图检查，保证后续内核/ABI 改动不会悄悄弄坏 Dillo。

### P2：可选增强（不阻塞）

- w3m/ELinks 终端浏览器作为无 Xorg 环境的备胎（若移植成本 < 1 天）。
- 代理配置、证书更新机制、下载目录/文件类型配置、打印/PDF 不优先。
- 展示性能优化（字体缓存、图片解码）仅在影响使用时做。

### P3：明确不做

- 不支持 JavaScript 的现代站点（登录、SPA、视频、支付）不在目标内。
- 不引入 Chromium/Electron/QtWebEngine/WebKitGTK/Gecko，不做 Dillo+NetSurf 融合，不写新引擎。

## 4. 需要重点观察的系统风险

1. **Dillo 不走内核内置 HTTP/TLS 栈**：它通过 glibc socket + 用户态 OpenSSL 走真实 e1000 路径；`net64_http` 验收通过不等于 Dillo 联网自动通过。
2. **线程/OpenSSL**：Dillo 默认多线程 DNS，官方文档提示 OpenSSL + detached thread 可能崩；HepuOS 线程清理路径此前有边界问题，先 `--disable-threaded-dns`，确认稳定后再评估开启。
3. **dpid / fork+exec**：Dillo 的本地文件/下载依赖 `dpid` 与 DPI 小程序，会压测 Unix socket、fork/exec、wait 与文件权限；若卡住先用本地 `file://` 与内置 HTTP 分流定位。
4. **字体链**：Xft/fontconfig/FreeType 任意一层缺文件或缓存都会显示方框或启动失败；英文最小验证和中文增强分开做，避免一次混在一起定位。
5. **镜像体积**：引入 FLTK/Dillo/字体/CA 前记录 rootfs 增量；单字体优先，不整包塞入完整 noto CJK。

## 5. 预计进度（单人有效开发）

- **P0 最小闭环**：3–5 天（FLTK/Dillo 编译顺利时）；若暴露新的 Linux ABI/线程/字体缺口，增加 2–4 天。
- **P1 可用收口**：3–5 天。
- 合计 **1–2 周**达到“HepuOS 内可启动、可看本地/简单网页、中文可见、键鼠可用”的轻量浏览器；不包含现代 JS 网页能力。