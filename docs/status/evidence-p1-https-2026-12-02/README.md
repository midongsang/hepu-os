# HTTPS GET 路由运行证据（2026-12-02）

## 结论

`net64_http.c` 已能解析 `https://`，默认端口 443，并走现有 TLS 1.2 客户端
完成真实加密 GET；shell `https` 命令也能直接执行。

- 自检构建 `TLS_E2E_SELFTEST=1` + QEMU e1000 + slirp + 宿主
  `openssl s_server :4433`：
  `[HTTP-E2E] HTTPS GET 通过 status=200 bytes=1690`。
- shell 内 `https https://10.0.2.2:4433/`：
  `https: HTTP 200, 1644 bytes`，正文为 s_server 的测试页。
- 默认构建全量 `GATE64: PASS`，VFS/POSIX/桌面路径未回退。

本批验证的是“HTTP 路径真的用上了 TLS 客户端”，不是再手工调一次
`tls12_client_run` 只握手。

## 改动

- `kernel/arch/x86_64/net64_http.c`
  - URL 解析改为 `http_url_t`：支持 `http://`、`https://`、无 scheme、
    显式 `:port`；默认 80/443；支持 IPv4/域名。
  - `http64_get_timeout` 遇 `https` 时把 `host/port/path` 交给
    `tls12_client_run`，返回解密后的原始 HTTP 响应；失败打印 TLS 阶段/原因。
  - 明文 HTTP 的非默认端口也写进 `Host` 头，避免显式 `:port` 被服务端按默认端口处理。
  - `http64_post` 明确拒绝 HTTPS POST（当前 TLS 客户端只做 GET 路径）。
  - HTTP/TLS 每次连接递增本地端口，避开 64 位 TCP 表按
    `local_port+remote` 匹配旧四元组导致第二次连接 SYN-ACK 被吞。
- `kernel/net/tls12_client.c`
  - 每次握手递增本地端口；非 443 的 Host 头带 `:port`。
- `kernel/net/tls12_e2e_selftest.c`
  - 直连 TLS1.2 GET 通过后，再调用 `http64_get_timeout("https://...")`
    走一遍 HTTP 路由；打印 `[HTTP-E2E]` 状态码/字节数/正文片段。
- `kernel/arch/x86_64/shell64.c`
  - 新增 `https <url>` 命令，打印状态码和正文。
- `tools/tls12_e2e.sh`
  - 同时等待 `TLS1.2 端到端通过` 与 `[HTTP-E2E] HTTPS GET 通过`，任一失败即失败。
- `tools/regress/https_shell_test.py`
  - QEMU e1000 启动测试镜像，pre-desktop shell 内执行
    `https https://10.0.2.2:4433/`，检查 `https: HTTP 200`。

## 复跑

```bash
# 真实 TLS + HTTPS 路由（脚本自动生成临时测试 CA，退出时删除测试头）
bash tools/tls12_e2e.sh /tmp/hepu_tls12_https

# shell 命令复测：先手工起 4433 测试服务端（证书由上面脚本生成）
(cd /tmp/hepu_tls12_https && \
  exec openssl s_server -accept 4433 -cert server.crt -key server.key \
    -www -tls1_2 -cipher 'AES128-GCM-SHA256:@SECLEVEL=0') &
python3 tools/regress/https_shell_test.py \
  /tmp/hepu_tls12_https/hepu64_tls_e2e.img /tmp/https_shell_serial.txt

# 默认构建全量门禁（会构建默认内核，不带 TLS_E2E_SELFTEST）
HEPU_GATE_RUNDIR=/tmp/hepu64_gate_https \
HEPU_GATE_IMG=/tmp/hepu64_gate_https.img \
HEPU_GATE_BUILD=/tmp/hepu64_gate_https_build \
  bash tools/gate64.sh
```

注意：`tools/tls12_e2e.sh` 用 `make -B TLS_E2E_SELFTEST=1` 构建；退出时会删除
`build_x86_64/tls12_e2e_selftest.o`，下一次默认 `make` 会按无宏配置重编，
默认门禁不会误带开机自检。若手工保留了该测试对象，跑默认门禁前必须
`make -C kernel/arch/x86_64 -B`。

## 产物哈希

默认构建：

- `build_x86_64/hepu-kernel64.bin`
  `d85ac95d41ad317a574e9619fb8a24ddc3ce67e0483372259ddbd3d2a58d4a13`
- `/tmp/hepu64_gate_https2.img`
  `7b6ca0a3aff0a2cab0b0e77b060db5619bd401ac330d31d46d67e17ed4c08907`

HTTPS 测试构建：

- `/tmp/hepu_tls12_https3/hepu64_tls_e2e.img`
  `db787b4502f6117b7674125acc899a31a3b81512ba449e42ea747d2675d64d29`

## 边界（如实标注）

- TLS 仍是 1.2、`TLS_RSA_WITH_AES_128_GCM_SHA256 (0x009C)`；不支持 TLS1.3、
  ECDHE/ECDSA、ChaCha20、会话恢复、ALPN。
- 生产默认 `tls12_trusted_ca.h` 是空锚；公开 HTTPS 站点不会通过证书链校验。
  本证据使用 `TLS_E2E_SELFTEST=1` 构建注入的临时测试 CA，不能解读为
  “已内置公共 CA”。
- 不支持 HTTPS POST、重定向跟随、chunked 解码、IPv6 字面量、userinfo。
- `https` 成功返回原始 HTTP 响应（含头部）；调用方需用
  `http64_get_status/body` 解析。
- 本地 s_server 在 4433 上验证；代码默认端口是 443，但未用真实 443 端口
  做公网证书验证，原因是空信任锚与 RSA-only 套件边界。

## 证据文件

- `serial-selftest.txt`：TLS1.2 + HTTPS 路由自检完整串口。
- `tls-https-summary.txt`：关键行摘要。
- `shell-https.txt`：shell `https` 命令实测串口（已剔除 Master-Key 行）。
- `gate64.log`、`gate-shell-*-serial.txt`、`gate-desktop-smp2-serial.txt`：
  默认构建全量门禁。
- `test-image.sha256`、`sha256.txt`：测试/默认产物哈希。
