# TLS1.2 客户端会话化与运行期信任锚（2026-12-08）

## 范围

`kernel/net/tls12_client.c` 原来只有 `tls12_client_run()`：握手、加密 GET、读响应、关闭绑在一个函数里，只能用静态单会话；生产编译期信任锚为空。本次做两步前置改造，不改变“TLS 尚未接 `logd`”的结论。

### 会话 API

`kernel/include/tls12_client.h` 新增：

- `tls12_client_open(hostname, port, result)`：TCP + TLS1.2 握手，返回不透明句柄；失败时内部关闭 TCP，返回 `NULL`。
- `tls12_client_write(conn, data, len)`：写应用数据记录，`len <= 1500`；成功返回请求长度。
- `tls12_client_read(conn, buf, max, out_len, timeout_s)`：读并解密应用数据；`>0` 字节数，`0` 对端 close_notify，`-1` 错误。
- `tls12_client_close(conn)`：尽力发 close_notify，再关闭 TCP，释放会话槽。

单槽静态池，同一时间只允许一个 TLS 连接；并发 `open` 返回 `Session` 失败。`tls12_client_run()` 保留为兼容包装：`open` → 可选 HTTP GET → `read` → `close`。

### 运行期信任锚

新增 `x509_clear_trusted_cas()`，装载前清空信任表，避免旧实现每次握手重复追加同一张 CA、16 次后耗尽槽位。

`tls12_prepare_trust_anchors()` 顺序：

1. 编译期 `tls12_trusted_ca_der_len > 0`：解析并装载（测试构建仍走这条）；
2. 否则从 `/cfg/tls-ca.der` 读一张 DER CA（上限 4095 字节），解析后装载；
3. 两者都没有：返回失败，握手失败关闭，不跳过验签。

只支持单张 DER CA，不支持 PEM 包或多级中间 CA 捆绑。

## 验证

### 1. 会话 API / HTTP 包装

`bash tools/tls12_e2e.sh /tmp/hepu_tls12_api3`：

```text
TLS-E2E: PASS
[TLS12] 结果: 握手完成 cipher=0x9c 证书链=1 张
[TLS12] 解密响应正文 1686 字节
[HTTP-E2E] HTTPS GET 通过 status=200 bytes=1686
```

串口见 `raw/serial-tls-api.log`。

### 2. 运行期 CA

用 `TLS_E2E_SELFTEST=1` 但临时头里 `tls12_trusted_ca_der_len=0` 构建，镜像 ext2 的 `/cfg/tls-ca.der` 放 793 字节测试 CA：

```text
[TLS12] 已从 /cfg/tls-ca.der 装载信任锚 (793 字节)
[TLS-E2E] 结果: 握手完成 cipher=0x9c 证书链=1 张
[TLS-E2E] 解密响应正文 1694 字节，片段: HTTP/1.0 200 ok
[TLS-E2E] TLS1.2 端到端通过
RUNTIME-CA-TLS: PASS
```

`raw/cfg-ls.txt` 记录 `/cfg` 目录内容；`raw/serial-runtime-ca.log` 是完整串口。

### 3. 默认构建与门禁

- 64 位默认构建 rc=0。
- 32 位根 Makefile 构建 rc=0；`tls12_client.c` 的 64 位 VFS 依赖和运行期 CA 代码用 `HEPU_KERNEL_64` 隔离，32 位只保留失败关闭的桩。
- `bash tools/gate64.sh` 完整 PASS：

```text
GATE64-SHELL smp=1: PASS
GATE64-SHELL smp=2: PASS
GATE64-DESKTOP smp=2: PASS
GATE64: PASS (serial shell UP/SMP2 + desktop SMP2)
```

首轮完整 gate 的 desktop 启动停在 IDE 容量探测后，标记未出现；同镜像单独复跑 `gate64.py --mode desktop --smp 2` PASS，再用 `HEPU_GATE_SKIP_BUILD=1` 完整复跑三项 PASS。首轮日志保留在 `raw/gate64-tlsapi3.log`，按启动 flake 处理并有独立复跑与完整复跑双重确认。

- `python3 tools/check_docs.py` 0/0；`python3 tools/gen_syscall_doc.py --check` PASS。

### 4. 顺带修复

`tools/tls12_e2e.sh` 的 cleanup 原来只删 `tls12_e2e_selftest.o`，不删 `kernel_main_64.o`。测试构建会把 `HEPU_TLS_E2E_SELFTEST` 引用留在 `kernel_main_64.o` 里，下一次默认 `gate64` 链接会报 `undefined reference to tls12_e2e_selftest`。现在 cleanup 同时删两个对象，默认门禁可接着跑。

## 边界

- 仍没有 `SYS_TLS_*` 或 `SYS_SYSLOG_TLS_SEND`，`logd` 不能直接调用。
- 32 位没有 TLS1.2 客户端，不承诺 TLS syslog。
- 单会话、无并发、无会话恢复、无 ALPN，仅 `TLS_RSA_WITH_AES_128_GCM_SHA256`。
- `/cfg/tls-ca.der` 的更新/轮换策略未定；当前是启动后首次握手时懒加载。

## 文件

- `raw/tls12-api-e2e.out`、`raw/serial-tls-api.log`：会话 API / HTTP 包装回归。
- `raw/runtime-ca-test.out`、`raw/serial-runtime-ca.log`、`raw/cfg-ls.txt`、`raw/server.log`、`raw/build.log`：运行期 CA 验收。
- `raw/gate64-tlsapi-final.log`、`raw/gate64-desktop-final.ser`、`raw/gate64-desktop-retry2.log`、`raw/gate64-desktop-retry2.ser`：最终门禁与桌面复跑。
- `raw/gate64-tlsapi3.log`：首轮 desktop flake。
- `raw/build32-tlsapi2.log`：32 位构建。
- `raw/tls-session-ca.patch`、`raw/diff-stat.txt`、`raw/git-status.txt`：代码差异与状态。
- `raw/checkdocs-tlsapi2.log`、`raw/syscallabi-tlsapi2.log`：文档/ABI 门禁。
