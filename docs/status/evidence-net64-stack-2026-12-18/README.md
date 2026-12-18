# 网络协议栈验收证据（2026-12-18）

对应状态文档：`docs/status/NET64_STACK_2026-12-18.md`。

镜像：`/home/user/hepu-cache/m2f1.img`（由 `mkimg.sh` 用最终内核与 `rootsrc/bin/net6_*64.elf` 重建）；内核 `build_x86_64/hepu-kernel64.bin` 1,329,464 字节，`__bss_end=0x2d44580`。QEMU 6.2.0，`-m 1024 -smp 1`（串口回归）/ `-smp 1`（双机线路），全部在 QEMU 内执行。

## 日志清单

- `serial-regress-up.log`：`ktest`（48/48 PASS）、`exec /bin/socket_test64.elf`（SYS-01 PASS）、`exec /bin/net6_test64.elf`（UDPv6/TCPv6 loopback PASS）、`ipv6`、`ping6 ::1`（reply received）。
- `wire6-client-qemu.log` / `wire6-server-qemu.log`：两台 QEMU 用 `-netdev socket,listen/connect=127.0.0.1:45679` + `-device e1000,mac=52:54:00:aa:bb:01/02` 二层直连；客户端 `UDPv6 wire PASS`、`TCPv6 wire PASS`、`ALL PASS`，服务端同。
- `ra6-slaac-qemu.log`：主机注入 ICMPv6 RA（单播含 SLLA+PIO `2001:db8:1::/64`，随后 `ff02::1` 组播含 `2001:db8:2::/64`）；guest `ipv6` 显示 link-local、两次全局地址更新及默认路由器。
- `http11-shell.log`：shell 内 `https` GET `/redirect`(302→200)、`/chunk`、`/plain`、`httppost` 与 `httphead`（本地 Python 测试服务端，已补 `do_HEAD`）。
- `dns-http-weather.log`：QEMU slirp 下 DHCP 绑定 + DNS 解析 `t.weather.itboy.net` + HTTP 200 2041 字节。
- `sha256.txt`：以上日志校验和。

## 复跑

```bash
cd /home/user/Doubao/chats/38452875115179010/hepu-os
export QEMU64=/home/user/Doubao/chats/38452875115179010/.toolchain/pkg/root2/usr/bin/qemu-system-x86_64
python3 /tmp/run_serial_cmds.py /home/user/hepu-cache/m2f1.img \
  'ktest' 'exec /bin/socket_test64.elf' 'exec /bin/net6_test64.elf' 'ipv6' 'ping6 ::1'
python3 docs/status/evidence-net64-stack-2026-12-18/repro/pair6wire.py > /tmp/w6a.txt
python3 docs/status/evidence-net64-stack-2026-12-18/repro/ra6test.py > /tmp/ra6.txt
# HTTP：先起 repro/http_custom.py 本地 8099 端口，再由 run_serial_cmds.py 执行 https/httppost/httphead
```

说明：`repro/` 是验收时 `/tmp` 脚本快照（写死镜像与 `/tmp` 输出路径）；`run_serial_cmds.py` 依赖 `tools/regress/gate64.py`，需在仓库根目录执行。宿主只做编译与串口/网络对端，断言与收发均在 HepuOS 内完成。