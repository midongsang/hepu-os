# TLS 1.2 真实端到端证据（2026-12-02）

状态：**完整握手 + 加密 GET 已复跑并留证**。`TLS_E2E_SELFTEST=1` 构建的 HepuOS 在真实
QEMU 中通过 e1000 + slirp 连接宿主 `openssl s_server`，完成证书校验、RSA 密钥交换、
双向 Finished、AES-128-GCM 记录层，并解出 `HTTP/1.0 200` 正文。

## 1. 环境

- 客户机：HepuOS 64 位测试镜像，`-nic user,model=e1000`，DHCP 得到 `10.0.2.15`，
  网关 `10.0.2.2`。
- 宿主：`openssl s_server` 监听 `0.0.0.0:4433`，仅启用
  `TLS_RSA_WITH_AES_128_GCM_SHA256 (0x009C)`，`-tls1_2`。
- 证书：测试 CA `CN=Hepu Test CA` 签发服务端证书 `CN=10.0.2.2`，
  SAN 为 `IP:10.0.2.2, DNS:localhost`；私钥只存在于临时工作目录，未入库。
- 信任锚：联调构建通过 `kernel/include/tls12_trusted_ca_test.h` 临时编入测试 CA；
  仓库默认 `kernel/include/tls12_trusted_ca.h` 仍为空锚，生产构建不会信任该测试 CA。

## 2. 复跑入口

```bash
bash tools/tls12_e2e.sh /tmp/tls12_script_final
```

脚本会生成临时 CA/服务端证书、写临时信任锚头、以 `TLS_E2E_SELFTEST=1` 强制重建内核、
构建镜像、启动 `openssl s_server` 与 QEMU，等待串口出现
`[TLS-E2E] TLS1.2 端到端通过` 后退出；退出时删除临时头并停止 QEMU/服务端。

## 3. 实测结果

串口关键行（完整日志 `serial.log`，摘要 `tls-e2e-summary.txt`）：

```text
[TLS-E2E] 本机 IP=10.0.2.15 网关=10.0.2.2
[TLS-E2E] 连接 10.0.2.2:4433，跑真实 TLS1.2 握手 + 加密 GET
[TLS12] Certificate: 收到 1 张证书
[TLS12] 主机名校验通过（SAN 优先 / CN 兜底）
[TLS12] 证书链信任锚校验通过
[TLS12] 加密 HTTP GET 已发送，等待响应...
[TLS12] 收到解密应用数据 1692 字节
[TLS-E2E] 结果: 握手完成 cipher=0x9c 证书链=1 张
[TLS-E2E] 解密响应正文 1692 字节，片段: HTTP/1.0 200 ok..Content-type: text/html...
[TLS-E2E] TLS1.2 端到端通过
```

脚本退出码 0，输出 `TLS-E2E: PASS`（`run.log`）。测试镜像 SHA-256 见 `image.sha256`。

同一源码（生产构建默认不带 `HEPU_TLS_E2E_SELFTEST`）跑 `bash tools/gate64.sh`：
`GATE64-SHELL smp=1/2 PASS`、`GATE64-DESKTOP smp=2 PASS`、整体 `GATE64: PASS`，
见 `gate64-full.txt`；生产门禁镜像哈希见 `gate64-image.sha256`。
`test-ca.crt` / `server.crt` / `server.log` 供证书链与套件复核。

## 4. 边界

- 仅覆盖 `TLS_RSA_WITH_AES_128_GCM_SHA256 (0x009C)` + TLS 1.2；TLS 1.3、ECDSA、
  ChaCha20、会话恢复、ALPN、OCSP/CRL 未做。
- 证书链只验证 1 张叶子证书到测试根 CA；中间证书链、多级 CA、主机名通配符仅按
  `x509_check_hostname` 现有能力覆盖。
- 本条只证明 TLS 客户端端到端可用；`net64_http` 的 `https://` GET 路由已于
  2026-12-02 后续接通，见 `docs/status/evidence-p1-https-2026-12-02/`。
- 测试 CA 私钥不随仓库保留；复跑脚本每次重新生成，旧证据中的证书不能用于其他环境。
