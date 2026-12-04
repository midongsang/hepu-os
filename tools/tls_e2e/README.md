# HepuOS 64 位内核 TLS 1.2 端到端测试（本分支 tools/tls_e2e）

分支：`feat/tls-real-2026-11-25`。本目录是本分支内的 e2e 脚本副本，复用兄弟
脚手架 `../hepu-work-tls-e2e/tools/tls_e2e/` 的思路（证书生成 / s_server /
QEMU 串口中继 / 断言），但构建出的是**本分支内核**的自检镜像。

## 1. 运行命令

```bash
cd /home/user/Doubao/chats/38452875115179010/hepu-work-tls

# 正向：合法证书 + s_server 监听，客户机自检跑真实握手 + 加密 GET
bash tools/tls_e2e/run_tls_e2e.sh

# 负向 1：s_server 用错误 SAN 证书，客户机应在主机名校验阶段失败
bash tools/tls_e2e/run_tls_e2e.sh bad-san

# 负向 2：不起 s_server，客户机应如实上报 TCP 连接失败（不伪完成）
bash tools/tls_e2e/run_tls_e2e.sh negative

# 复用已有镜像，不重新构建
HEPU_SKIP_BUILD=1 bash tools/tls_e2e/run_tls_e2e.sh
```

环境变量：`HEPU_SKIP_BUILD=1`、`HEPU_BOOT_TIMEOUT=90`、`HEPU_PORT=4433`。

## 2. 文件清单

| 文件 | 作用 |
| --- | --- |
| `gen_certs.sh` | 本地 CA（RSA 2048 + SHA-256）+ 合法证书（SAN `DNS:localhost,IP:10.0.2.2`）+ 错误 SAN 负向证书；幂等，打印 SHA-256 |
| `start_s_server.sh` | 启停 `openssl s_server`：`-accept 4433 -www -tls1_2 -msg`；pidfile 只杀自己 |
| `serial_relay.py` | 串口 unix socket 中继：guest TX 落日志，FIFO 回注 guest RX |
| `run_qemu_guest.sh` | QEMU 启动 / 等待 / 断言 / 停止；slirp `e1000`、`-display none`、pidfile 清理 |
| `inject_trusted_ca.sh` | 测试信任锚注入：CA PEM → DER → C 数组写回 `kernel/include/tls12_trusted_ca.h`；`restore` 还原空锚 |
| `build_image.sh` | 自检镜像构建（flock `/tmp/hepu-img64.lock`，`make TLS_E2E_SELFTEST=1`），出图后还原空锚 |
| `run_tls_e2e.sh` | 总驱动：证书 → 镜像 → s_server → QEMU → 串口断言 → 汇总 → 清理 |

## 3. 固定运行时路径（/tmp）

- 运行时根目录：`/tmp/hepu-tls-e2e/`
- 证书：`/tmp/hepu-tls-e2e/certs/{ca,server,server-bad}.{crt,key}`
- 日志：`serial.log`（客户机串口）、`s_server.log`（宿主握手）、`summary.txt`
- pidfile：`qemu.pid`、`relay.pid`、`s_server.pid`
- 锁：`/tmp/hepu-img64.lock`（镜像构建）、`/tmp/hepu-tls4433.lock`（4433 联调）
- 运行镜像副本：`/tmp/hepu-tls-e2e/hepu64.img`

## 4. 客户机自检接线（编译期门控，默认关闭）

73753fa 基线 64 位镜像直进桌面，串口无 `hepu@os` 提示符，sendkey / FIFO
注入只在桌面回显，**无法在命令行敲 `tls12` 驱动握手**。因此本分支在
`kernel/net/tls12_e2e_selftest.c` 加了一个默认关闭的开机自检探针：

- 打开方式：`make TLS_E2E_SELFTEST=1`（等价 `-DHEPU_TLS_E2E_SELFTEST`）；
- 流程：等 DHCP 拿到非 0 IP → 打印本机 IP / 网关 → 连 `10.0.2.2:4433` 跑
  一次真实 TLS1.2 握手 + 加密 GET → 阶段、套件、证书链张数、失败阶段/原因、
  响应片段打串口；
- **默认构建（gate.sh / regress64.sh）不进入这段代码**：默认产物中无
  `tls12_e2e_selftest` 符号，自检代码整文件包在 `#if` 内。

## 5. 串口断言口径

正向（`positive`）必须在 `serial.log` 依次出现：

1. `[TLS12] sent ClientHello` —— ClientHello 已发；
2. `[TLS12] ServerHello: version=0x0303` —— ServerHello 协商参数；
3. `[TLS12] Certificate: 收到` —— 证书消息收到；
4. `[TLS12] 证书链信任锚校验通过` —— 证书校验结果；
5. `[TLS12] 服务端 Finished verify_data 校验通过` —— Finished 完成；
6. `[TLS-E2E] TLS1.2 端到端通过` —— 应用数据解密成功。

负向：

- `bad-san`：抓到 ClientHello / ServerHello / Certificate 后，必须出现
  `[TLS12][FAIL]`（主机名与 SAN/CN 不匹配），不得置加密；
- `negative`：不起 s_server，客户机上报 TCP 连接失败（阶段 `TCP`），与 TLS
  握手失败分开记录。

## 6. 已实现 / 未实现边界

已实现：TLS 1.2；RSA 密钥交换套件 `TLS_RSA_WITH_AES_128_GCM_SHA256 (0x009C)`；
证书链签名验签 / 有效期 / SAN(优先)+CN(兜底) 主机名 / 信任锚；真实 transcript
(SHA-256) 双向 Finished 校验；AES-128-GCM 记录层；加密 HTTP GET。

未实现（边界，不在本次交付）：TLS 1.3；ECDHE-* / ECDSA 套件；ChaCha20；
PSK；会话恢复；ALPN；压缩。RSA 验签仅支持 PKCS#1 v1.5 SHA-256，无 PSS。
测试信任锚由 `inject_trusted_ca.sh` 在编译期编入，仓库默认版本为空锚。

## 7. 已知时序边界

- 客户机 → 宿主 `10.0.2.2:4433` 的 TCP 可达性以本驱动实跑串口日志为准；
  此前基线只验证过 slirp 出站到外网与宿主 loopback 自握手。
- 2 核环境下 DHCP / ARP 在启动后数十秒出现，`HEPU_BOOT_TIMEOUT` 偏紧时可调大。
