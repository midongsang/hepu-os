# 源码掌握续读证据（2026-12-28，第三批：TCP/HTTP/TLS1.2/GFX/syscall）

> 用户指令：“继续”。本轮只读精读 64 位主线源码并更新掌握档案/开放项，**未改产品源码、未动未提交的 drvupd WIP、未重建镜像/未跑 QEMU**。
> 源码引用基于 `HEAD = b30afa1e`（工作区有用户未提交 WIP，单独隔离，不计入结论）。`gfx64.c`、`net64_tcp.c`、`net64_http.c`、`kernel/net/tls12_client.c` 与 HEAD 一致；`syscall64_full.c` 采用 `git show HEAD:...` 的副本核对。

## 1. 本轮补读清单与核实事实

| 区域 | 关键源码/行号 | 核实结果 |
|---|---|---|
| TCP 容量与缓冲 | `kernel/arch/x86_64/net64_tcp.c:11-56,58-109,583,754` | `TCP_MAX_CONNECTIONS=64`；每连接内存块 `tcp_mem_t` 内嵌 RX `256KB`、TX `32KB`、4 个 OOO 槽（约 294 KiB/连接），由 `kmalloc(sizeof(tcp_mem_t))` 按连接分配；64 个连接全部活跃约需 18.4 MiB（来自 32 MiB kheap）。控制表/槽为静态，连接失败可回收 CLOSED 槽。 |
| TCP 收发与状态机 | `net64_tcp.c:28-38,297-362,747-930,1042-1255,1549-1687` | 状态含 CLOSED/LISTEN/SYN_SENT/SYN_RCVD/ESTABLISHED/FIN_WAIT1/FIN_WAIT2/CLOSE_WAIT/LAST_ACK/TIME_WAIT/CLOSING；出站段经 32 槽 `g_tcp_txq` 延迟队列，公共入口释放 `g_tcp_lock` 后调用 `tcp64_tx_drain()`，避免 `ip64_send`/ARP 等待嵌套 `net64_poll()` 重入状态机。`tcp64_handle_inner()` 校验长度 >=20、data_offset 20..length、IPv4/IPv6 校验和，解析 MSS/WS；listener 收到 SYN 分配子槽并 `tcp_init_child`；支持 OOO 重组、延迟 ACK（40ms）、FIN、重传、TIME_WAIT 4s、FIN_WAIT2 60s、零窗口探针。 |
| HTTP 客户端 | `kernel/arch/x86_64/net64_http.c:4-15,82-95,284-301,350,412,446-456,470-481,493-543` | GET/POST/HEAD；`HTTP_HDR_MAX=1024`、`HTTP_URL_MAX=640`、`HTTP_REDIRECT_MAX=4`；支持 Host 端口、Content-Length、chunked 解码与 301/302/303/307/308 重定向（最多 4 次）；拒绝 IPv6 字面量。明文 connect 超时 5s、默认 `http64_get` 传输超时 15s（`http64_get_timeout`）；响应缓冲上限由调用方给出（`cap=max_response-1` 保证 NUL）。HTTPS 仅允许 GET 且无 body（`:446-456`），POST/HEAD 明确不支持，HTTPS 走 `tls12_client_run`。 |
| TLS1.2 客户端 | `kernel/net/tls12_client.c:9,62-66,467-538,731-770,895-980,995-1017`；`kernel/include/tls12_client.h:14-58` | 仅 TLS1.2 + RSA 密钥交换套件 `TLS_RSA_WITH_AES_128_GCM_SHA256 (0x009C)`；真实证书链日期校验、SAN 优先/CN 兜底主机名校验、编译期信任锚或运行时 `/cfg/tls-ca.der`（上限 4096 B）链验签；transcript 哈希与双向 Finished 校验；单静态会话槽 `g_tls_conns[1]`（`:119,898`）不支持并发；`tls12_client_write` 单次 len 上限 1500；不支持 TLS1.3/ECDHE/ECDSA/ChaCha/PSK/会话恢复/压缩/ALPN。 |
| GFX 后台缓冲与模式 | `kernel/arch/x86_64/gfx64.c:50-51,243-328,1870-1935,1992-2035,2137-2184` | 后台缓冲按 `w*h*4` 向 PMM 申请页并清零；旧缓冲进入 4 槽退休表，至少经过 `GFX_BB_GRACE_TICKS=1000` ticks 且有后续 present 才回收，避免无锁绘制在途 UAF；`gfx64_switch_runtime_mode()` 先 reserve（失败返回 -5）再走 bochs dispi，失败检查 BAR/回滚；启动模式表从物理 `0x6100` 读取，最多 16 项，过滤 `w 320..4096/h 200..2304` 后去重排序。**`gfx64_fb_mode_set/restore` 忽略 reserve 返回值（新登记 `OPEN-GFX-BB-01`）**。 |
| syscall 分派与边界 | `kernel/arch/x86_64/syscall64_full.c`（HEAD）：269 个 `static int64_t (wrap_|sys_)` 函数；`:2333-2430,2577-2638,3177-3228,5199-5323,6921-7065` | 注册口径仍为 154 项（113 语义 + 39 外部 + 2 ENOSYS）；`syscall64_dispatch()` 使用每 CPU `g_syscall64_handled[16]` 与返回值分离；Linux 号表按进程 env_type 翻译，未映射号直接 ENOSYS（不落回原生表）；seccomp 对翻译前原始号 `seccomp_nr` 做检查；未知/空表项去重日志后返回 -38；select/poll/ppoll 接 poll64，mremap 委派 `mm64_mremap`；`prlimit64` 仅 RLIMIT_NOFILE(7) 可写，其余只读/EPERM；`ioctl` 覆盖 dsp/input/tty/fbdev/FIONBIO/TIOCGWINSZ/FIONREAD，fbdev `FBIOPUT_VSCREENINFO` 需取得 FB owner；`wrap_fb_acquire` 一次映射后台缓冲/前台 LFB 并按最大运行时模式预留 VA，异 pid 返回 -16，失败清理映射。 |

## 2. 新开放项 `OPEN-GFX-BB-01`（P3）复核

- 位置：`kernel/arch/x86_64/gfx64.c:2137-2164`（`gfx64_fb_mode_set` 在 `:2161` 调用 `gfx64_back_buffer_reserve(ow, oh)` 未检查返回值，随后清屏并返回 0）；`:2166-2184`（`gfx64_fb_mode_restore` 在 `:2181` 同样忽略返回值并清 `g_fb_mode_saved.valid`）。
- 对照：同文件 `gfx64_switch_runtime_mode()` `:2009` 对 reserve 失败返回 `-5`；`back_buf_reserve_locked()` `:265-326` 在 PMM 分配失败时保留旧 `back_buffer/back_buf_pages`，不改变旧尺寸。
- 后果：模式已切到更大 `ow×oh`，但后台缓冲仍是旧小尺寸；后续 32bpp 绘制按 `gfx_width*4` 新 pitch/`gfx_height` 写入旧缓冲，可造成内核物理页越界写。入口为 `SYS_IOCTL(FBIOPUT_VSCREENINFO)`（`syscall64_full.c:2577-2608`，需取得 FB owner），需内存紧张或大模式导致 `pmm64_alloc_pages` 失败。
- 本轮未在 QEMU 中做 OOM/大模式触发；按用户规则登记 `docs/status/OPEN_BUGS.md` 并同步 `docs/planning/ROADMAP.md`、`docs/status/CODE_HYGIENE_AUDIT_2026-12-28.md` §7。

## 3. 本轮未覆盖（保持诚实）

- 未重跑 QEMU / OVMF 与镜像重建；未改动产品代码、未动 drvupd WIP。
- 未逐行读完 `syscall64_full.c` 剩余 150+ 个轻量 wrapper、`gfx64.c` 渲染/字体/模糊算法、`net64_tcp.c` 拥塞窗口细节与 `net64_*` 其余协议（ARP/DHCP/IPv6 分片等）、HTTP DNS/重定向边界全部组合、`desk_shell.c` 11k 行界面细节、32 位内核/旧 hpdesk 栈与真机/发布流水线。