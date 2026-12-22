---
title: "P3 远期项：真实阻塞点与前置条件（2026-11-18 核对）"
status: historical
updated: 2026-12-08
owner: planning
---
# P3 远期项：真实阻塞点与前置条件（2026-11-18 核对）

本文只写**已经用代码确认**的阻塞点，不写"将来也许"。每条给：现状证据、为什么现在做不了、解锁它需要什么。

---

## P3-2 GPS 定位 + 天气联网

**现状**：`kernel/arch/x86_64/gps64.c` 289 行，`grep` 全文无 `http`/`net64`/`socket` 调用 —— 只有驱动骨架，没有取数路径。

**为什么做不了**：GPS 需要 NMEA 数据源（串口/蓝牙模块）。QEMU 没有 GPS 设备，接了也无数据可验。天气部分已由 `hpdesk.c` 的 HTTP 链路覆盖（`t.weather.itboy.net`，见 0.61.0）。

**解锁条件**：一个真实的 GPS 模块（USB/串口 NMEA）+ 真机。到那一步只需把 `gps64.c` 的 `gps_get_fix()` 输出接进桌面天气卡，代码量不大。

---

## P3-3 驱动在线下载

**现状**：`kmod64.c` 已编入 Makefile，但无 HTTP 下载路径（`grep 'http' kmod64.c` 为空）。

**为什么做不了**：它依赖两件未就绪的事 —— ① 驱动签名校验仍未开始（P0-6，只有 XTEA 对称加密在 crypto 里）；② HTTPS 下载链路已打通（`net64_http` + `tls12_client.c`，2026-12-02 证据 `docs/status/evidence-p1-https-2026-12-02/`），但生产信任锚仍为空。**没有签名校验的在线驱动下载是安全债，不能先做。**

---

## P3-4 Rust 用户态服务

**现状**：`Makefile:210-232` 已有完整机制 —— `HAVE_CARGO := $(shell which cargo)`，有 cargo 时构建 12 个 Rust ELF（`hello-rust/cat/echo/sysinfo/file-server/...`），无 cargo 时整体跳过（避免"没装 Rust 导致 32 位内核编不出来"）。

**为什么做不了**：本机 `command -v cargo rustc` 为空。而且这套构建要 `nightly` + `-Z build-std=core,alloc` + 自定义 `hepu-i686.json` target，装齐的成本是几百 MB + 网络。

**解锁条件**：装 rustup + nightly + 对应 target；然后 `make` 会按现有规则产出 12 个 ELF 并打进 initrd。**机制本身已验证设计正确（有 cargo/无 cargo 两条分支都在），缺的只是工具链。**

---

## P3-5 安全审计闭环（TLS/HTTPS 已接）

**现状（关键）**：旧 `kernel/net/tls.c:183` 的 `hepu_tls_handshake()` 仍是模拟握手；但 64 位 HTTPS 路径不经过它，走的是 `kernel/net/tls12_client.c` 的真实实现——发 ClientHello、收 ServerHello/Certificate、验 X.509 链/SAN、RSA 密钥交换、双向 Finished、AES-128-GCM 记录层。

**已解锁**：`net64_http.c` 已解析 `https://`（默认 443）并调用 `tls12_client_run`；2026-12-02 对宿主 `openssl s_server` 完成真实加密 GET，`[HTTP-E2E] status=200 bytes=1690`，shell `https` 返回 `HTTP 200, 1644 bytes`，全量 `GATE64: PASS`。证据 `docs/status/evidence-p1-https-2026-12-02/`。

**仍开放**：
1. 生产默认 `tls12_trusted_ca.h` 为空锚；2026-12-08 已支持 `/cfg/tls-ca.der` 单张 DER CA 运行期装载并验证，但还没有公共 CA 包、多根/中间 CA 捆绑和更新轮换策略。
2. 只支持 `TLS_RSA_WITH_AES_128_GCM_SHA256`；TLS1.3、ECDHE/ECDSA、ChaCha20、ALPN、会话恢复未做。
3. 安全审计仍需覆盖新的 TLS/HTTP 路径（证书输入、密钥生命周期、响应边界、重定向/chunked 处理）。
4. HTTPS POST 未支持，`http64_post` 明确拒绝。

**验收**：能对一个真实服务器完成握手并拿到可解密应用数据（已完成，测试 CA）；下一阶段验收是公共 CA 站点 + 明确审计结论。

---

## P3-6 64 位 VFS 抽象层

**现状**：已分派给"文档/epoll/VFS"线在做（`kernel/fs/vfs64.c` + ext2 后端 + 只读伪设备验收）。本文不重复。

---

## P3-1 兼容层（Windows / Android / Mach-O）

**现状**：Linux 兼容层按进程 `env_type` 已做（P1-2）；Windows 只有 `gen_winhello.py` 生成器，Mach-O 只有 `gen_macho.py`，**都没有加载器**。

**为什么做不了（短期）**：这是"另一个操作系统级工程" —— PE 加载器要处理导入表/TLS 回调/SEH，Android 要 ART 运行时或至少 Houdini 式转译，Mach-O 要处理 dyld 链。不是补一个文件能完成的。

**可先做的切面**：只做"PE 最小加载器"（能加载一个无导入、无 TLS 的 EXE 并跑 `main`），验证 `kernel/shared/compat/` 的目录结构与 env_type 判定是否够用。这个切面有明确验收，不需要全量兼容。
