---
title: OPEN-05 64 位 logd TLS syslog 取证
status: active
sys_version: 0.64.0
updated: 2026-12-09
owner: status
source_of_truth: kernel/arch/x86_64/
---

# OPEN-05：64 位 `logd` 接 TLS1.2 远程 syslog（2026-12-09）

## 结论

64 位 `logd` 已可通过新增的 `SYS_SYSLOG_TLS_SEND(242)` 把 RFC5424 事件发到远程
syslog TLS 服务端，不再只有明文 UDP/TCP。本轮测试 `LOGD-TLS-E2E: PASS`：

- 串口协商 `cipher=0x9c (RSA-AES128-GCM-SHA256)`；
- 默认编译期空锚，运行期从测试镜像 `/cfg/tls-ca.der` 装载 801 字节 CA；
- 证书链、主机名（目标 IP `10.0.2.2` 的 IP SAN）与双向 Finished 全部通过；
- 宿主 TLS 服务端收到 16 条 RFC5424 报文，首条为
  `<14>1 2026-12-09T08:56:26+08:00 hepu-os logd - - - 00000001 ... INFO boot64 ...`；
- logd 状态：`consumed=16 ... remote=16/0 queue=0/0/0/0`；
- 32 位根构建 `rc=0`，`build_v250/hepu-kernel.bin` 4.0M；32 位仍不识别 `tls` 配置。

## 实现范围

- 新增 `SYS_SYSLOG_TLS_SEND(242)`，参数与 240/241 一致：`buf、len、dest_ip、dest_port`；
  `SYS_MAX` 从 242 扩到 243。
- 64 位 `wrap_syslog_tls_send()`：用户指针校验 + `copy_from_user`（≤1024 B）→ 目标 IP 转
  点分十进制主机名 → `tls12_client_open` → `tls12_client_write` → `tls12_client_close`。
  每条报文一条 TLS1.2 短会话，只写一条应用记录，不读取响应。
- 证书信任锚：编译期锚优先；默认空锚时从 `/cfg/tls-ca.der` 懒加载单张 DER CA；都没有则
  失败关闭。服务端证书必须包含目标 IP 的 SAN（或 CN）。
- `logd` 的 `/var/log/hepu/syslog.conf` 第三段新增 `tls`；缺省仍是 UDP，`tcp`/`udp`
  行为不变。TLS 失败仍写现有 `syslog.queue`，保持至少一次语义。
- 32 位 `logd32` 不认 `tls`，遇到时整份配置无效、远端关闭；本地落盘不受影响。32 位号表
  不登记 242。

## 复跑

```bash
cd /home/user/Doubao/chats/38452875115179010/hepu-os
JOBS=4 bash tools/logd_tls_e2e.sh /tmp/hepu_logd_tls_e2e
```

脚本会：

1. 生成测试 CA 与服务端证书（SAN=`IP:10.0.2.2,DNS:localhost`）；
2. 删除可能残留的 TLS e2e 测试对象，按默认空锚重建 64 位内核、用户态 `logd` 与单盘镜像；
3. 从镜像 MBR 提取 ext2 分区，写入 `/cfg/tls-ca.der` 与
   `/var/log/hepu/syslog.conf`（内容 `10.0.2.2 6514 tls`），再写回；
4. 在宿主 `127.0.0.1:6514` 启 Python TLS 服务端，只开 TLS1.2 +
   `AES128-GCM-SHA256`；
5. QEMU 桌面模式 `-nic user,model=e1000` 启动，等待桌面每 6s 拉起的 `logd` 完成发送；
6. 断言服务端收到 `hepu-os logd` 报文，并等待 `remote=` 成功计数。

注意：`tools/tls12_e2e.sh` 的测试构建会把临时测试 CA 编进 `tls12_client.o`。如果直接复用
该对象，默认内核会误走“编译期信任锚”，运行期 `/cfg/tls-ca.der` 不会生效；本脚本已在第
2 步删除该对象与 `tls12_e2e_selftest.o`，确保验证的是默认空锚 + 运行期 CA 路径。

## 关键证据

- `raw/logd-tls-e2e.out`：脚本标准输出；第 11 行 `LOGD-TLS-E2E: PASS`，其后为服务端收到的报文清单。
- `raw/serial.log`：QEMU 串口；含 `cipher=0x9c`、`已从 /cfg/tls-ca.der 装载信任锚 (801 字节)`、
  `证书链信任锚校验通过`、`双向 Finished 校验通过`。
- `raw/server.log`：宿主 TLS 服务端 16 次 `CONN`/`RECV`。
- `raw/received.log`：16 条 RFC5424 报文，均以 `hepu-os logd` 开头。
- `raw/tls-syslog-summary.txt`：串口过滤摘要。
- `raw/gate64.log`、`raw/gate64-summary.txt`：最终 `GATE64: PASS`（shell UP/SMP2 + desktop SMP2）。
- `raw/build64.log`、`raw/build-user.log`、`raw/build32.log`、`raw/mkimg.log`：构建日志。
- `raw/image.sha256`：测试镜像哈希。
- `raw/syscall-abi.txt`：`SYSCALL_ABI: PASS registered=114 semantic=75 external=36 enotsup=3`。
- `raw/checkdocs.txt`：`当前版本: 0.64.0`、`warns=0 errors=0`。
- `raw/ca.crt`、`raw/server.crt`、`raw/ca.der`：公开证书与测试 CA DER；私钥未入库。

## 边界

- 242 是专用 syslog 发送，不是通用 `SYS_TLS_OPEN/WRITE/READ/CLOSE`；用户态不能借它做任意
  TLS 隧道。
- 单静态 TLS 会话槽、无并发、无会话恢复、无 ALPN、仅
  `TLS_RSA_WITH_AES_128_GCM_SHA256`。
- 每条事件一次完整握手；16 条事件的测试已能完成，但高事件量下 CPU/延迟成本明显，连接复用
  或批发送未做。
- 主机名固定为 `dest_ip` 的点分十进制，证书必须带 IP SAN/CN；DNS 主机名与独立 CA 路径未做。
- `/cfg/tls-ca.der` 单张 DER、首次握手懒加载；轮换、过期检查和失败告警未做。
- 32 位无 TLS；`logd32` 遇到 `tls` 会关闭远端，这是本轮明确边界。
- 未做 RFC5424 TLS 服务端的应用层 ACK/去重；仍依赖 TLS 传输与本地 `syslog.queue`。
