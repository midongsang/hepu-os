/* ============================================================================
 * 赫普OS 64位 - BSD Socket API（内核 loopback 实现）
 *
 * SYS-01：把 socket 组从 ENOSYS 接到真实内核对象。
 * 本轮覆盖：socket/bind/listen/connect/accept/getsockname/getpeername/
 * sendto/recvfrom/socketpair/shutdown/setsockopt/getsockopt/close。
 * 传输路径只做本机 loopback（用户态 TCP echo 测试用），不冒充真实网卡收发。
 * ========================================================================== */

#include <stdint.h>
#include <stddef.h>
#include "socket64.h"

extern void *kmalloc(size_t size);
extern void kfree(void *ptr);
extern void vga_printf(const char *fmt, ...);
extern int copy_from_user(void *kernel_dst, const void *user_src, size_t size);
extern int copy_to_user(void *user_dst, const void *kernel_src, size_t size);
extern void *memcpy(void *dst, const void *src, size_t n);
extern void *memset(void *dst, int c, size_t n);
extern int user_process_get_current_pid(void);
extern uint64_t user_process_nofile_cur(void);

/* 真实网卡协议栈（net64）桥接入口。AF_INET 客户端 socket 走这里；
 * AF_UNIX 与本地监听端口仍走本文件的 loopback 实现。 */
extern int tcp64_connect(uint32_t remote_ip, uint16_t remote_port, uint16_t local_port);
extern int tcp64_listen(uint16_t port);
extern int tcp64_accept(int listen_sock);
extern int tcp64_listener_pending(int listen_sock);
extern int tcp64_get_peer(int sock, uint32_t *ip, uint16_t *port, uint16_t *lport);
extern int tcp64_send(int sock, const uint8_t *data, int length);
extern int tcp64_recv(int sock, uint8_t *buffer, int max_len);
extern int tcp64_recv_ex(int sock, uint8_t *buffer, int max_len, int flags);
extern int tcp64_release(int sock);
extern int tcp64_close(int sock);
extern int tcp64_shutdown(int sock, int how);
extern int tcp64_get_state(int sock);
extern int tcp64_pending(int sock);
extern int tcp64_can_send(int sock);
extern int tcp64_take_error(int sock);
extern void tcp64_set_nodelay(int sock, int on);
extern int udp64_bind(uint16_t port);
extern int udp64_bind_ex(uint16_t port, uint32_t bound_ip, int reuse);
extern int udp64_get_port(int sock);
extern int udp64_set_peer(int sock, uint32_t peer_ip, uint16_t peer_port);
extern int udp64_unbind(int sock);
extern int udp64_send_ex(uint32_t dst_ip, uint16_t src_port, uint16_t dst_port,
                         const uint8_t *data, int data_len, uint8_t ttl);
extern int udp64_send(uint32_t dst_ip, uint16_t src_port, uint16_t dst_port,
                      const uint8_t *data, int data_len);
extern int udp64_recv(int sock, uint8_t *buffer, int max_len,
                      uint32_t *src_ip, uint16_t *src_port);
extern int udp64_recv_ex(int sock, uint8_t *buffer, int max_len,
                         uint32_t *src_ip, uint16_t *src_port,
                         uint32_t *dst_ip, uint16_t *dst_port, int peek);
extern int udp64_pending(int sock);
extern int udp64_take_error(int sock);
extern void net64_poll(void);
extern uint32_t eth64_get_ip(void);
extern int udp6_bind(uint16_t port, int reuse);
extern int udp6_unbind(int sock);
extern int udp6_get_port(int sock);
extern int udp6_set_peer(int sock, const uint8_t peer[16], uint16_t port);
extern int udp6_set_bound_ip(int sock, const uint8_t ip[16]);
extern int udp6_sendto_sock(int sock, const uint8_t dst[16], uint16_t dst_port,
                            const uint8_t *data, int len);
extern int udp6_recvfrom(int sock, uint8_t *buf, int max_len,
                         uint8_t src_out[16], uint16_t *sport_out,
                         uint8_t dst_out[16], uint16_t *dport_out, int peek);
extern int udp6_pending(int sock);
extern int udp6_take_error(int sock);
extern int tcp6_connect(const uint8_t remote[16], uint16_t remote_port, uint16_t local_port);
extern int tcp6_listen(uint16_t port);
extern int tcp6_get_peer(int sock, uint8_t ip[16], uint16_t *port, uint16_t *lport);
extern int tcp6_get_local(int sock, uint8_t ip[16], uint16_t *lport);
extern int ipv6_addr_is_any(const uint8_t *a);
extern int ipv6_addr_is_loopback(const uint8_t *a);
extern int ipv6_addr_is_multicast(const uint8_t *a);
extern uint64_t pit64_get_ms(void);

#define SOCK64_MAX       128
#define SOCK64_BUF_SIZE  524288
#define AF_INET_        2
#define AF_INET6_       10
#define AF_UNIX_        1
#define SOCK_STREAM_    1
#define SOCK_DGRAM_     2

#define SOCK64_EBADF    (-9)
#define SOCK64_EFAULT   (-14)
#define SOCK64_EINVAL   (-22)
#define SOCK64_EMFILE   (-24)
#define SOCK64_ENOTCONN (-107)
#define SOCK64_EAGAIN   (-11)
#define SOCK64_ECONNREFUSED (-111)
#define SOCK64_ECONNRESET (-104)
#define SOCK64_ETIMEDOUT (-110)
#define SOCK64_EPIPE    (-32)
#define SOCK64_EADDRINUSE (-98)
#define SOCK64_EDESTADDRREQ (-89)
#define SOCK64_ENETUNREACH (-101)
#define SOCK64_EMSGSIZE (-90)
#define SOCK64_EISCONN (-106)
#define SOCK64_EALREADY (-114)
#define SOCK64_EINPROGRESS (-115)
#define SOCK64_ENOPROTOOPT (-92)
#define SOCK64_EAFNOSUPPORT (-97)
#define SOCK64_EOPNOTSUPP (-95)
#define SOCK64_EPROTONOSUPPORT (-93)

typedef struct socket64 {
    int used;
    int fd;
    int owner_pid;          /* 创建该 socket 的用户态 PID（无则调度 PID） */
    int owner_proc;         /* 创建该 socket 的调度器 PID，fork 继承判定用 */
    int domain;
    int type;
    int protocol;
    int state;              /* 1=open 2=bound 3=listening 4=connected */
    uint16_t local_port;
    uint32_t local_ip;
    uint16_t remote_port;
    uint32_t remote_ip;
    int is_v6;
    uint8_t local_ip6[16];
    uint8_t remote_ip6[16];
    uint8_t *rx;
    uint32_t rx_len;
    uint32_t rx_pos;
    struct socket64 *peer;
    int backlog;
    int listen_fd;
    int is_server_side;
    int accepted;
    int rx_closed;
    int tx_closed;
    int nonblock;
    int net_kind;           /* 0=loopback 1=TCP(net64) 2=UDP(net64) 3=TCP listener */
    int net_slot;           /* tcp64 连接下标 / udp64 槽位 */
    /* 套接字选项（常用子集） */
    int reuseaddr;
    int broadcast;
    int keepalive;
    int nodelay;
    int rcvtimeo_ms;
    int sndtimeo_ms;
    int linger_onoff;
    int linger_sec;
    int sndbuf;
    int rcvbuf;
    int cloexec;
    int connecting;         /* 非阻塞 TCP connect 进行中 */
    int connect_errno;      /* 非阻塞 connect 失败后的待取 errno（SO_ERROR） */
} socket64_t;

static socket64_t g_socks[SOCK64_MAX];
static int g_inited;
static int g_next_fd;
static uint16_t g_next_ephemeral;

static void ensure_init(void)
{
    if (g_inited) return;
    memset(g_socks, 0, sizeof(g_socks));
    g_next_fd = 256;   /* 与文件 fd 区（3..255）分开，且全部低于 FD_SETSIZE=1024 */
    g_next_ephemeral = 40000;
    g_inited = 1;
}

int socket64_init(void)
{
    ensure_init();
    return 0;
}

static int sock_current_pid(void)
{
    extern int process64_get_current_pid(void);
    extern int user_process_get_current_pid(void);
    int up = user_process_get_current_pid();
    if (up > 0) return up;
    return process64_get_current_pid();
}

static socket64_t *find_sock(int fd)
{
    ensure_init();
    for (int i = 0; i < SOCK64_MAX; i++) {
        socket64_t *s = &g_socks[i];
        if (s->used && s->fd == fd) return s;
    }
    return NULL;
}


/* OPEN-FS-NOFILE-SOCK-01: socket fd 高号段（256..1023）同样受
 * 当前进程 RLIMIT_NOFILE 软限制约束；上限夹到 1024（FD_SETSIZE）。 */
static int sock64_nofile_limit(void)
{
    uint64_t nl = user_process_nofile_cur();
    if (nl > 1024) nl = 1024;
    return (int)nl;
}

static socket64_t *alloc_sock_ex(int domain, int type, int protocol, int *limit_hit)
{
    ensure_init();
    if (limit_hit) *limit_hit = 0;
    /* fd 号在 256..1023 之间找空号复用；必须低于 glibc FD_SETSIZE=1024，
     * 否则 Fl::add_fd 等 select/FD_SET 客户端会触发 __fdelt_chk abort
     * （Dillo/FLTK 实测 X 连接 fd=1027 直接 buffer overflow detected）。
     * 用循环取模而不是掩码，确保范围严格落在 256..1023。
     * OPEN-FS-NOFILE-SOCK-01: 扫描上限再夹到当前进程 RLIMIT_NOFILE。 */
    int limit = sock64_nofile_limit();
    int range = limit - 256;
    if (range <= 0) {
        if (limit_hit) *limit_hit = 1;
        return NULL;
    }
    int newfd = -1;
    for (int try = 0; try < range; try++) {
        int cand = 256 + ((g_next_fd - 256 + try) % range);
        int used = 0;
        for (int j = 0; j < SOCK64_MAX; j++)
            if (g_socks[j].used && g_socks[j].fd == cand) { used = 1; break; }
        if (!used) { newfd = cand; g_next_fd = cand + 1; break; }
    }
    if (newfd < 0) {
        if (limit_hit) *limit_hit = 1;
        return NULL;
    }
    for (int i = 0; i < SOCK64_MAX; i++) {
        if (g_socks[i].used) continue;
        memset(&g_socks[i], 0, sizeof(g_socks[i]));
        /* 接收环按需分配（见 send）：监听/未收发 socket 不占 512KB。 */
        g_socks[i].used = 1;
        g_socks[i].fd = newfd;
        {
            extern int process64_get_current_pid(void);
            int up = user_process_get_current_pid();
            g_socks[i].owner_pid = up > 0 ? up : process64_get_current_pid();
            g_socks[i].owner_proc = process64_get_current_pid();
        }
        g_socks[i].domain = domain;
        g_socks[i].type = type;
        g_socks[i].protocol = protocol;
        g_socks[i].state = 1;
        g_socks[i].net_kind = 0;
        g_socks[i].net_slot = -1;
        return &g_socks[i];
    }
    return NULL;
}

static socket64_t *alloc_sock(int domain, int type, int protocol)
{
    return alloc_sock_ex(domain, type, protocol, NULL);
}

static void free_sock(socket64_t *s)
{
    if (!s) return;
    if ((s->net_kind == 1 || s->net_kind == 3) && s->net_slot >= 0)
        tcp64_close(s->net_slot);       /* 正常关闭：发 FIN，由协议栈进入 FIN_WAIT/TIME_WAIT */
    else if (s->net_kind == 2 && s->net_slot >= 0) {
        if (s->is_v6) udp6_unbind(s->net_slot);
        else udp64_unbind(s->net_slot);
    }
    if (s->peer && s->peer->peer == s) {
        s->peer->peer = NULL;
        /* 对端关闭：让还活着的一端看到 EOF/HUP，而不是在 poll 里永久睡死。 */
        s->peer->rx_closed = 1;
    }
    if (s->rx) kfree(s->rx);
    memset(s, 0, sizeof(*s));
}

static uint16_t alloc_port(void)
{
    uint16_t p = g_next_ephemeral++;
    if (g_next_ephemeral == 0) g_next_ephemeral = 40000;
    return p;
}

static int read_addr(const void *uaddr, int addrlen, uint16_t *port, uint32_t *ip)
{
    uint8_t a[16];
    if (!uaddr) return SOCK64_EFAULT;
    if (addrlen < 8) return SOCK64_EINVAL;
    int n = addrlen > 16 ? 16 : addrlen;
    memset(a, 0, sizeof(a));
    if (copy_from_user(a, uaddr, (size_t)n) != 0) return SOCK64_EFAULT;
    if (a[0] != AF_INET_ && a[0] != AF_UNIX_) return SOCK64_EAFNOSUPPORT;
    *port = (uint16_t)(((uint16_t)a[2] << 8) | a[3]);
    *ip = ((uint32_t)a[4] << 24) | ((uint32_t)a[5] << 16) |
          ((uint32_t)a[6] << 8) | a[7];
    return 0;
}

static int sock64_copy_addr_out(void *uaddr, int *uaddrlen, const uint8_t *a, int len)
{
    int ulen = 0;
    if (!uaddr || !uaddrlen) return SOCK64_EFAULT;
    if (copy_from_user(&ulen, uaddrlen, sizeof(int)) != 0) return SOCK64_EFAULT;
    if (ulen < 0) ulen = 0;
    int n = ulen < len ? ulen : len;
    if (n > 0 && copy_to_user(uaddr, a, (size_t)n) != 0) return SOCK64_EFAULT;
    if (copy_to_user(uaddrlen, &len, sizeof(int)) != 0) return SOCK64_EFAULT;
    return 0;
}
static int write_addr(void *uaddr, int *uaddrlen, uint16_t port, uint32_t ip)
{
    uint8_t a[16];
    int len = 16;
    if (!uaddr || !uaddrlen) return SOCK64_EFAULT;
    memset(a, 0, sizeof(a));
    a[0] = AF_INET_;
    a[1] = 0;
    a[2] = (uint8_t)(port >> 8);
    a[3] = (uint8_t)port;
    a[4] = (uint8_t)(ip >> 24);
    a[5] = (uint8_t)(ip >> 16);
    a[6] = (uint8_t)(ip >> 8);
    a[7] = (uint8_t)ip;
    return sock64_copy_addr_out(uaddr, uaddrlen, a, len);
}

static int read_addr6(const void *uaddr, int addrlen, uint16_t *port, uint8_t ip6[16])
{
    uint8_t a[28];
    if (!ip6) return SOCK64_EINVAL;
    if (!uaddr) return SOCK64_EFAULT;
    if (addrlen < 24) return SOCK64_EINVAL;
    int n = addrlen > 28 ? 28 : addrlen;
    memset(a, 0, sizeof(a));
    if (copy_from_user(a, uaddr, (size_t)n) != 0) return SOCK64_EFAULT;
    if (a[0] != AF_INET6_ || a[1] != 0) return SOCK64_EAFNOSUPPORT;
    *port = (uint16_t)(((uint16_t)a[2] << 8) | a[3]);
    memcpy(ip6, a + 8, 16);
    return 0;
}

static int write_addr6(void *uaddr, int *uaddrlen, uint16_t port, const uint8_t ip6[16])
{
    uint8_t a[28];
    int len = 28;
    if (!uaddr || !uaddrlen) return SOCK64_EFAULT;
    memset(a, 0, sizeof(a));
    a[0] = AF_INET6_; a[1] = 0;
    a[2] = (uint8_t)(port >> 8);
    a[3] = (uint8_t)port;
    if (ip6) memcpy(a + 8, ip6, 16);
    return sock64_copy_addr_out(uaddr, uaddrlen, a, len);
}

/* ---------------- net64 真实协议栈桥接辅助 ---------------- */

static void sock64_wait_sched(void)
{
    extern int process64_current_is_idle(void);
    extern int uthread_remote_active_self(void);
    /* AP 远程线程独占 runner（CR3 属于 owner），不能进程级 yield；
     * 调用等待循环顶部有取消安全点响应 owner 退出。 */
    if (process64_current_is_idle() || uthread_remote_active_self()) {
        __asm__ volatile("sti; hlt; cli" ::: "memory");
    } else {
        __asm__ volatile("sti" ::: "memory");
        { extern void process64_yield(void); process64_yield(); }
    }
}

static void sock64_net_pump(void)
{
    net64_poll();
}

/* 保证 UDP socket 已在 udp64 端口表里绑定（首次 connect/send/recv 时懒绑定）。 */
static int sock64_udp_ensure_bound(socket64_t *s)
{
    if (s->net_kind == 2 && s->net_slot >= 0) return 0;
    uint16_t fixed = s->local_port;
    uint32_t bind_ip = s->local_ip;
    int slot = udp64_bind_ex(fixed, bind_ip, s->reuseaddr);
    if (slot < 0 && fixed != 0 && s->reuseaddr) {
        /* 有些游戏服务端重复 bind 同一端口：带 reuse 重试 */
        slot = udp64_bind_ex(fixed, 0, 1);
    }
    if (slot < 0) return (fixed != 0) ? SOCK64_EADDRINUSE : SOCK64_EAGAIN;
    int p = udp64_get_port(slot);
    if (p < 0) { udp64_unbind(slot); return SOCK64_EAGAIN; }
    s->local_port = (uint16_t)p;
    s->net_slot = slot;
    s->net_kind = 2;
    if (s->state == 4 && s->remote_ip != 0)
        udp64_set_peer(slot, s->remote_ip, s->remote_port);
    return 0;
}

static int sock64_udp_send_to(socket64_t *s, const void *ubuf, int len,
                              uint32_t dst_ip, uint16_t dst_port)
{
    if (len < 0) return SOCK64_EINVAL;
    if (len == 0) return 0;
    if (len > 1472) return SOCK64_EMSGSIZE;   /* MTU 1500 - IP20 - UDP8 */
    if (dst_ip == 0 || dst_port == 0) return SOCK64_EDESTADDRREQ;
    int rc = sock64_udp_ensure_bound(s);
    if (rc != 0) return rc;
    uint8_t kb[1472];
    if (copy_from_user(kb, ubuf, (size_t)len) != 0) return SOCK64_EFAULT;
    int r = udp64_send_ex(dst_ip, s->local_port, dst_port, kb, len, 64);
    if (r < 0) return SOCK64_ENETUNREACH;
    return len;
}

static int sock64_udp_recv_from(socket64_t *s, void *ubuf, int len, int flags,
                                int force_block, void *src, int *srclen)
{
    if (len <= 0) return 0;
    int rc = sock64_udp_ensure_bound(s);
    if (rc != 0) return rc;
    if (len > 1500) len = 1500;
    uint8_t kb[1500];
    uint64_t start = pit64_get_ms();
    int wait_ms = s->rcvtimeo_ms > 0 ? s->rcvtimeo_ms : 10000;
    int peek = (flags & 0x02) != 0;   /* MSG_PEEK */
    for (;;) {
        { extern void uthread_remote_cancel_point(void);
          uthread_remote_cancel_point(); }
        sock64_net_pump();
        int ue = udp64_take_error(s->net_slot);
        if (ue) return -ue;
        uint32_t sip = 0; uint16_t sport = 0;
        uint32_t dip = 0; uint16_t dport = 0;
        int r = udp64_recv_ex(s->net_slot, kb, len, &sip, &sport,
                              &dip, &dport, peek);
        if (r > 0) {
            if (copy_to_user(ubuf, kb, (size_t)r) != 0) return SOCK64_EFAULT;
            if (src && srclen) {
                uint32_t use_ip = sip ? sip : s->remote_ip;
                uint16_t use_port = sport ? sport : s->remote_port;
                int wrc = write_addr(src, srclen, use_port, use_ip);
                if (wrc != 0) return wrc;
            }
            return r;
        }
        if (r < 0) return SOCK64_EAGAIN;
        int should_block = force_block || (!s->nonblock && !(flags & 0x40));
        if (!should_block) return SOCK64_EAGAIN;
        if ((uint64_t)(pit64_get_ms() - start) > (uint64_t)wait_ms) return SOCK64_EAGAIN;
        sock64_wait_sched();
    }
}

static int sock64_udp6_ensure_bound(socket64_t *s)
{
    if (s->net_kind == 2 && s->net_slot >= 0) return 0;
    uint16_t fixed = s->local_port;
    int slot = udp6_bind(fixed, s->reuseaddr);
    if (slot < 0) return fixed ? SOCK64_EADDRINUSE : SOCK64_EAGAIN;
    int p = udp6_get_port(slot);
    if (p < 0) { udp6_unbind(slot); return SOCK64_EAGAIN; }
    s->local_port = (uint16_t)p;
    s->net_slot = slot;
    s->net_kind = 2;
    if (!ipv6_addr_is_any(s->local_ip6)) udp6_set_bound_ip(slot, s->local_ip6);
    if (s->state == 4) udp6_set_peer(slot, s->remote_ip6, s->remote_port);
    return 0;
}

static int sock64_udp6_send_to(socket64_t *s, const void *ubuf, int len,
                               const uint8_t dst_ip6[16], uint16_t dst_port)
{
    if (len < 0) return SOCK64_EINVAL;
    if (len == 0) return 0;
    if (len > 1452) return SOCK64_EMSGSIZE;
    if (ipv6_addr_is_any(dst_ip6) || dst_port == 0) return SOCK64_EDESTADDRREQ;
    int rc = sock64_udp6_ensure_bound(s);
    if (rc != 0) return rc;
    uint8_t kb[1452];
    if (copy_from_user(kb, ubuf, (size_t)len) != 0) return SOCK64_EFAULT;
    int r = udp6_sendto_sock(s->net_slot, dst_ip6, dst_port, kb, len);
    if (r < 0) return r;
    return len;
}

static int sock64_udp6_recv_from(socket64_t *s, void *ubuf, int len, int flags,
                                 int force_block, void *src, int *srclen)
{
    if (len <= 0) return 0;
    int rc = sock64_udp6_ensure_bound(s);
    if (rc != 0) return rc;
    if (len > 1460) len = 1460;
    uint8_t kb[1460];
    uint64_t start = pit64_get_ms();
    int wait_ms = s->rcvtimeo_ms > 0 ? s->rcvtimeo_ms : 10000;
    int peek = (flags & 0x02) != 0;
    for (;;) {
        { extern void uthread_remote_cancel_point(void);
          uthread_remote_cancel_point(); }
        sock64_net_pump();
        int ue = udp6_take_error(s->net_slot);
        if (ue) return -ue;
        uint8_t sip[16] = {0}, dip[16] = {0};
        uint16_t sport = 0, dport = 0;
        int r = udp6_recvfrom(s->net_slot, kb, len, sip, &sport, dip, &dport, peek);
        if (r > 0) {
            if (copy_to_user(ubuf, kb, (size_t)r) != 0) return SOCK64_EFAULT;
            if (src && srclen) {
                if (ipv6_addr_is_any(sip)) memcpy(sip, s->remote_ip6, 16);
                if (!sport) sport = s->remote_port;
                int wrc = write_addr6(src, srclen, sport, sip);
                if (wrc != 0) return wrc;
            }
            return r;
        }
        if (r < 0) return SOCK64_EAGAIN;
        int should_block = force_block || (!s->nonblock && !(flags & 0x40));
        if (!should_block) return SOCK64_EAGAIN;
        if ((uint64_t)(pit64_get_ms() - start) > (uint64_t)wait_ms) return SOCK64_EAGAIN;
        sock64_wait_sched();
    }
}

static int sock64_tcp6_connect_real(socket64_t *s, const uint8_t ip6[16], uint16_t port)
{
    uint16_t lport = s->local_port ? s->local_port : alloc_port();
    int slot = tcp6_connect(ip6, port, lport);
    if (slot < 0) return slot == -101 ? SOCK64_ENETUNREACH : SOCK64_EAGAIN;
    s->is_v6 = 1;
    s->net_kind = 1;
    s->net_slot = slot;
    s->local_port = lport;
    s->remote_port = port;
    memcpy(s->remote_ip6, ip6, 16);
    s->connect_errno = 0;
    tcp64_set_nodelay(slot, s->nodelay);
    if (s->nonblock) {
        s->connecting = 1;
        return SOCK64_EINPROGRESS;
    }

    uint64_t start = pit64_get_ms();
    __asm__ volatile("sti" ::: "memory");
    for (;;) {
        { extern void uthread_remote_cancel_point(void);
          uthread_remote_cancel_point(); }
        sock64_net_pump();
        int st = tcp64_get_state(slot);
        if (st == 4) {
            s->state = 4;
            uint8_t lip[16]; uint16_t lp = lport;
            if (tcp6_get_local(slot, lip, &lp) == 0) memcpy(s->local_ip6, lip, 16);
            return 0;
        }
        if (st == 0 || st < 0) {
            int err = tcp64_take_error(slot);
            tcp64_release(slot);
            s->net_kind = 0; s->net_slot = -1;
            if (err == 101 || err == 113) return SOCK64_ENETUNREACH;
            if (err == 110) return SOCK64_ETIMEDOUT;
            return SOCK64_ECONNREFUSED;
        }
        if ((uint64_t)(pit64_get_ms() - start) > 10000u) {
            tcp64_release(slot);
            s->net_kind = 0; s->net_slot = -1;
            return SOCK64_ETIMEDOUT;
        }
        sock64_wait_sched();
    }
}

/* 真实 TCP 连接：调用 tcp64_connect 后泵网络等 SYN-ACK（10 秒超时）。 */
static int sock64_tcp_connect_real(socket64_t *s, uint32_t ip, uint16_t port)
{
    if (eth64_get_ip() == 0) return SOCK64_ENETUNREACH;
    uint16_t lport = s->local_port ? s->local_port : alloc_port();
    int slot = tcp64_connect(ip, port, lport);
    if (slot < 0) return SOCK64_EAGAIN;
    s->net_kind = 1;
    s->net_slot = slot;
    s->local_port = lport;
    s->local_ip = eth64_get_ip();
    s->remote_ip = ip;
    s->remote_port = port;
    s->connect_errno = 0;
    tcp64_set_nodelay(slot, s->nodelay);
    if (s->nonblock) {
        s->connecting = 1;
        return SOCK64_EINPROGRESS;
    }

    uint64_t start = pit64_get_ms();
    __asm__ volatile("sti" ::: "memory");
    for (;;) {
        { extern void uthread_remote_cancel_point(void);
          uthread_remote_cancel_point(); }
        sock64_net_pump();
        int st = tcp64_get_state(slot);
        if (st == 4) { s->state = 4; return 0; }
        if (st == 0 || st < 0) {
            int err = tcp64_take_error(slot);
            tcp64_release(slot);
            s->net_kind = 0; s->net_slot = -1;
            if (err == 101) return SOCK64_ENETUNREACH;
            if (err == 113) return SOCK64_ENETUNREACH;
            if (err == 110) return SOCK64_ETIMEDOUT;
            return SOCK64_ECONNREFUSED;
        }
        if ((uint64_t)(pit64_get_ms() - start) > 10000u) {
            tcp64_release(slot);
            s->net_kind = 0; s->net_slot = -1;
            return SOCK64_ETIMEDOUT;
        }
        sock64_wait_sched();
    }
}

/* 真实 TCP 发送：协议栈单包最多 1500 字节，这里按 1200 分片发送。
 * from_user=1 时接用户指针；0 时 buf 已是内核缓冲（sendmsg/writev 路径）。 */
static int sock64_tcp_send_buf(socket64_t *s, const void *buf, int len,
                               int from_user, int flags)
{
    if (len <= 0) return 0;
    uint8_t kb[1200];
    int sent = 0;
    uint64_t start = pit64_get_ms();
    int wait_ms = s->sndtimeo_ms > 0 ? s->sndtimeo_ms : 15000;
    while (sent < len) {
        { extern void uthread_remote_cancel_point(void);
          uthread_remote_cancel_point(); }
        int n = len - sent;
        if (n > 1200) n = 1200;
        int st = tcp64_get_state(s->net_slot);
        if (st != 4 && st != 7) return sent > 0 ? sent : SOCK64_EPIPE;
        if (from_user) {
            if (copy_from_user(kb, (const uint8_t *)buf + sent, (size_t)n) != 0)
                return SOCK64_EFAULT;
        } else {
            memcpy(kb, (const uint8_t *)buf + sent, (size_t)n);
        }
        int r = tcp64_send(s->net_slot, kb, n);
        if (r > 0) { sent += r; sock64_net_pump(); continue; }
        if (r == -11) {
            /* 发送缓冲满（EAGAIN）：非阻塞直接返回，阻塞等待 ACK 腾空间 */
            if (s->nonblock || (flags & 0x40)) return sent > 0 ? sent : SOCK64_EAGAIN;
            if ((uint64_t)(pit64_get_ms() - start) > (uint64_t)wait_ms)
                return sent > 0 ? sent : SOCK64_EAGAIN;
            sock64_net_pump();
            sock64_wait_sched();
            continue;
        }
        if (r < 0) return sent > 0 ? sent : (r == -1 ? SOCK64_ECONNRESET : r);
        return sent > 0 ? sent : SOCK64_ECONNRESET;
    }
    return sent;
}

/* 真实 TCP 接收：支持 MSG_PEEK / MSG_DONTWAIT / MSG_WAITALL；
 * 对端 FIN 且缓冲取尽后返回 0（EOF），RST/超时通过 errno 返回。 */
static int sock64_tcp_recv_buf(socket64_t *s, void *ubuf, int len, int flags, int force_block)
{
    if (len <= 0) return 0;
    if (len > 65536) len = 65536;
    uint8_t *kb = (uint8_t *)kmalloc((size_t)len);
    if (!kb) return SOCK64_EAGAIN;
    uint64_t start = pit64_get_ms();
    int wait_ms = s->rcvtimeo_ms > 0 ? s->rcvtimeo_ms : 15000;
    int ret = SOCK64_EAGAIN;
    int total = 0;
    int waitall = (flags & 0x100) != 0 && (flags & 0x02) == 0;
    int peek = (flags & 0x02) != 0;
    for (;;) {
        { extern int uthread_remote_cancel_pending(void);
          extern void uthread_remote_cancel_self(void);
          if (uthread_remote_cancel_pending()) {
              kfree(kb);
              (void)uthread_remote_cancel_self();
          } }
        sock64_net_pump();
        int r = tcp64_recv_ex(s->net_slot, kb + total, len - total, flags);
        if (r > 0) {
            total += r;
            if (peek || !waitall || total >= len) { ret = total; break; }
            /* MSG_WAITALL：还差一部分，继续等 */
        } else if (r < 0) {
            ret = total > 0 ? total : (r == -1 ? SOCK64_ECONNRESET : r);
            break;
        } else {
            int st = tcp64_get_state(s->net_slot);
            if (total > 0) { ret = total; break; }
            if (st != 4 && st != 2 && st != 7 && st != 5 && st != 6) {
                int err = tcp64_take_error(s->net_slot);
                ret = err ? -err : 0;   /* 0 = EOF */
                break;
            }
            if (st == 7) {
                /* CLOSE_WAIT 且接收缓冲已空 = EOF */
                ret = 0;
                break;
            }
            int should_block = force_block || (!s->nonblock && !(flags & 0x40));
            if (!should_block) { ret = SOCK64_EAGAIN; break; }
            if (!force_block && (uint64_t)(pit64_get_ms() - start) > (uint64_t)wait_ms) {
                ret = SOCK64_EAGAIN; break;
            }
            sock64_wait_sched();
            continue;
        }
        int should_block = force_block || (!s->nonblock && !(flags & 0x40));
        if (!should_block) { ret = total; break; }
        if ((uint64_t)(pit64_get_ms() - start) > (uint64_t)wait_ms) { ret = total; break; }
        sock64_wait_sched();
    }
    if (ret > 0) {
        if (copy_to_user(ubuf, kb, (size_t)ret) != 0) ret = SOCK64_EFAULT;
    }
    kfree(kb);
    return ret;
}

int socket64_socket(int domain, int type, int protocol)
{
    if (domain != AF_INET_ && domain != AF_INET6_ && domain != AF_UNIX_) return SOCK64_EAFNOSUPPORT;
    /* Linux 允许把 SOCK_NONBLOCK/SOCK_CLOEXEC 或进 type（glibc 默认这么干，
     * Xorg 的 _XSERVTransSocketCreate 就是 socket(PF_LOCAL, SOCK_STREAM|SOCK_CLOEXEC)）。
     * 必须先剥掉这两位再判类型，否则直接 EINVAL → "Unable to open socket"。 */
    int base_type = type & 0xF;
    if (base_type != SOCK_STREAM_ && base_type != SOCK_DGRAM_) return SOCK64_EINVAL;
    if (protocol != 0 && protocol != 6 && protocol != 17) return SOCK64_EPROTONOSUPPORT;
    if (base_type == SOCK_STREAM_ && protocol == 17) return SOCK64_EPROTONOSUPPORT;
    if (base_type == SOCK_DGRAM_ && protocol == 6) return SOCK64_EPROTONOSUPPORT;
    int sflags = type & ~0xF;
    if (sflags & ~(0x800 | 0x80000)) return SOCK64_EINVAL;
    type = base_type;
    int limit_hit = 0;
    socket64_t *s = alloc_sock_ex(domain, type, protocol, &limit_hit);
    if (!s) return limit_hit ? SOCK64_EMFILE : SOCK64_EAGAIN;
    if (sflags & 0x800) s->nonblock = 1;
    if (sflags & 0x80000) s->cloexec = 1;
    return s->fd;
}

int socket64_bind(int fd, const void *addr, int addrlen)
{
    socket64_t *s = find_sock(fd);
    if (!s) return SOCK64_EBADF;
    if (s->state != 1) return SOCK64_EINVAL;
    if (s->domain == AF_INET6_) {
        uint16_t port6 = 0; uint8_t ip6[16];
        int rc6 = read_addr6(addr, addrlen, &port6, ip6);
        if (rc6 != 0) return rc6;
        s->is_v6 = 1;
        s->local_port = port6 ? port6 : alloc_port();
        memcpy(s->local_ip6, ip6, 16);
        s->state = 2;
        if (s->type == SOCK_DGRAM_) {
            int brc = sock64_udp6_ensure_bound(s);
            if (brc != 0) { s->state = 1; return brc; }
        }
        return 0;
    }
    uint16_t port; uint32_t ip;
    int rc = read_addr(addr, addrlen, &port, &ip);
    { uint8_t fam = 0xFF; extern int copy_from_user(void*,const void*,unsigned long);
      if (addr && addrlen > 0) copy_from_user(&fam, addr, 1); }
    if (rc != 0) return rc;
    if (s->domain == AF_INET_ && s->type == SOCK_DGRAM_) {
        s->local_port = port;
        s->local_ip = ip;
        int brc = sock64_udp_ensure_bound(s);
        if (brc != 0) return brc;
        s->state = 2;
        return 0;
    }
    int bport = port ? port : alloc_port();   /* Linux bind(0) 由内核分配临时端口 */
    if (port) {
        for (int i = 0; i < SOCK64_MAX; i++) {
            socket64_t *o = &g_socks[i];
            if (!o->used || o == s || o->domain != AF_INET_ ||
                o->type != SOCK_STREAM_ || o->local_port != port) continue;
            if (o->state != 2 && o->state != 3) continue;
            if (o->local_ip == ip || o->local_ip == 0 || ip == 0)
                return SOCK64_EADDRINUSE;
        }
    }
    s->local_port = bport;
    s->local_ip = ip;
    s->state = 2;
    return 0;
}

int socket64_listen(int fd, int backlog)
{
    socket64_t *s = find_sock(fd);
    if (!s) return SOCK64_EBADF;
    if (s->type != SOCK_STREAM_) return SOCK64_EOPNOTSUPP;
    if (s->state != 1 && s->state != 2) return SOCK64_EINVAL;
    if (s->local_port == 0) s->local_port = alloc_port();
    s->backlog = backlog > 0 ? backlog : 1;
    s->state = 3;
    if (s->domain == AF_INET6_) {
        int lo6 = ipv6_addr_is_loopback(s->local_ip6);
        if (!lo6) {
            int slot6 = tcp6_listen(s->local_port);
            if (slot6 >= 0) { s->is_v6 = 1; s->net_kind = 3; s->net_slot = slot6; }
        }
        return 0;
    }
    /* AF_INET 且非纯 loopback 地址：同时挂到真实 net64 TCP 监听表 */
    if (s->domain == AF_INET_ && s->local_ip != 0x7F000001u) {
        if (eth64_get_ip() != 0 || s->local_ip == 0) {
            int slot = tcp64_listen(s->local_port);
            if (slot >= 0) { s->net_kind = 3; s->net_slot = slot; }
        }
    }
    return 0;
}

/* 推进非阻塞 connect：0=已建立，-EINPROGRESS=仍在握手，其余负值为失败 errno。
 * 失败时记录 connect_errno 供 SO_ERROR 读取，并释放协议栈槽位。 */
static int sock64_connect_progress(socket64_t *s)
{
    if (!s->connecting) {
        if (s->connect_errno) return -s->connect_errno;
        return s->state == 4 ? 0 : -SOCK64_EINPROGRESS;
    }
    sock64_net_pump();
    int st = tcp64_get_state(s->net_slot);
    if (st == 4) {
        s->state = 4;
        s->connecting = 0;
        return 0;
    }
    if (st <= 0) {
        int err = tcp64_take_error(s->net_slot);
        if (s->net_slot >= 0) tcp64_release(s->net_slot);
        s->net_kind = 0;
        s->net_slot = -1;
        s->connecting = 0;
        s->state = 1;
        int e;
        if (err == 101 || err == 113) e = 101;
        else if (err == 110) e = 110;
        else if (err == 104) e = 104;
        else e = 111;
        s->connect_errno = e;
        return -e;
    }
    return -SOCK64_EINPROGRESS;
}

int socket64_connect(int fd, const void *addr, int addrlen)
{
    socket64_t *s = find_sock(fd);
    if (!s) return SOCK64_EBADF;
    if (s->connecting) {
        int pr = sock64_connect_progress(s);
        if (pr == 0) return SOCK64_EISCONN;
        if (pr == -SOCK64_EINPROGRESS) return SOCK64_EALREADY;
        return pr;   /* 失败：把真实 errno 返回给本次 connect */
    }
    if (s->state == 4 && s->type == SOCK_STREAM_) return SOCK64_EISCONN;
    if (s->state != 1 && s->state != 2) return SOCK64_EINVAL;
    if (s->domain == AF_INET6_) {
        uint16_t port6 = 0; uint8_t ip6[16];
        int rc6 = read_addr6(addr, addrlen, &port6, ip6);
        if (rc6 != 0) return rc6;
        if (port6 == 0) return SOCK64_EINVAL;
        s->is_v6 = 1;
        if (s->type == SOCK_DGRAM_) {
            memcpy(s->remote_ip6, ip6, 16);
            s->remote_port = port6;
            int brc = sock64_udp6_ensure_bound(s);
            if (brc != 0) return brc;
            udp6_set_peer(s->net_slot, ip6, port6);
            s->state = 4;
            return 0;
        }
        int lo6 = ipv6_addr_is_loopback(ip6);
        socket64_t *l6 = NULL;
        if (lo6) {
            for (int i = 0; i < SOCK64_MAX; i++) {
                socket64_t *l = &g_socks[i];
                if (!l->used || l->state != 3 || l->local_port != port6 ||
                    l->domain != AF_INET6_) continue;
                if (!ipv6_addr_is_any(l->local_ip6) && !ipv6_addr_is_loopback(l->local_ip6)) continue;
                l6 = l; break;
            }
            if (!l6) return SOCK64_ECONNREFUSED;
        } else {
            return sock64_tcp6_connect_real(s, ip6, port6);
        }
        /* ::1 loopback：走本机内存队列 */
        socket64_t *server6 = alloc_sock(AF_INET6_, s->type, s->protocol);
        if (!server6) return SOCK64_EAGAIN;
        server6->is_v6 = 1;
        server6->state = 4;
        server6->local_port = l6->local_port;
        memcpy(server6->local_ip6, l6->local_ip6, 16);
        if (ipv6_addr_is_any(server6->local_ip6)) {
            uint8_t loop[16] = {0}; loop[15] = 1;
            memcpy(server6->local_ip6, loop, 16);
        }
        server6->remote_port = alloc_port();
        server6->peer = s;
        server6->is_server_side = 1;
        server6->listen_fd = l6->fd;
        s->local_port = server6->remote_port;
        s->remote_port = port6;
        memcpy(s->remote_ip6, ip6, 16);
        uint8_t loop[16] = {0}; loop[15] = 1;
        memcpy(s->local_ip6, loop, 16);
        s->peer = server6;
        s->state = 4;
        return 0;
    }
    uint16_t port; uint32_t ip;
    int rc = read_addr(addr, addrlen, &port, &ip);
    if (rc != 0) return rc;
    if (port == 0) return SOCK64_EINVAL;

    /* AF_INET SOCK_DGRAM：直接走 net64 UDP（glibc DNS 解析走这里）。 */
    if (s->domain == AF_INET_ && s->type == SOCK_DGRAM_) {
        s->remote_ip = ip;
        s->remote_port = port;
        int brc = sock64_udp_ensure_bound(s);
        if (brc != 0) return brc;
        udp64_set_peer(s->net_slot, ip, port);
        s->state = 4;
        return 0;
    }

    /* 仅目标为 127/8 时才走本机 loopback 监听队列；外部地址走真实协议栈。 */
    int target_loopback = (s->domain == AF_INET_) && ((ip >> 24) == 127u);
    socket64_t *listener = NULL;
    if (s->domain == AF_UNIX_ || target_loopback) {
        for (int i = 0; i < SOCK64_MAX; i++) {
            socket64_t *l = &g_socks[i];
            if (!l->used || l->state != 3 || l->local_port != port ||
                l->domain != s->domain) continue;
            if (s->domain == AF_INET_ && l->local_ip != 0 &&
                (l->local_ip >> 24) != 127u) continue;
            listener = l;
            break;
        }
    }
    if (!listener) {
        if (s->domain == AF_INET_ && !target_loopback)
            return sock64_tcp_connect_real(s, ip, port);
        return SOCK64_ECONNREFUSED;
    }

    socket64_t *server = alloc_sock(s->domain, s->type, s->protocol);
    if (!server) return SOCK64_EAGAIN;
    /* loopback 服务端端点属于监听者（accept 方）的 fd 命名空间，
     * 不是发起 connect 的客户端进程。 */
    server->owner_pid = listener->owner_pid;
    server->owner_proc = listener->owner_proc;
    server->state = 4;
    server->local_port = listener->local_port;
    server->local_ip = listener->local_ip;
    server->remote_port = alloc_port();
    server->remote_ip = 0;
    server->peer = s;
    server->is_server_side = 1;
    server->listen_fd = listener->fd;
    server->accepted = 0;

    s->local_port = server->remote_port;
    /* 127/8 目的地：本地地址取 127.0.0.1（getsockname 不能回 0.0.0.0）。 */
    s->local_ip = (s->domain == AF_INET_) ? 0x7F000001u : 0;
    s->remote_port = port;
    s->remote_ip = ip;
    s->peer = server;
    s->state = 4;
    return 0;
}

static int socket64_accept_ex(int fd, void *addr, int *addrlen, int flags)
{
    socket64_t *listener = find_sock(fd);
    if (!listener) return SOCK64_EBADF;
    if (flags & ~(0x800 | 0x80000)) return SOCK64_EINVAL;
    if (listener->state != 3) return SOCK64_EINVAL;

    uint64_t start = pit64_get_ms();
    for (;;) {
        { extern void uthread_remote_cancel_point(void);
          uthread_remote_cancel_point(); }
        if (!find_sock(fd)) return SOCK64_EBADF;
        for (int i = 0; i < SOCK64_MAX; i++) {
            socket64_t *s = &g_socks[i];
            if (!s->used || !s->is_server_side || s->accepted) continue;
            if (s->listen_fd != listener->fd) continue;
            s->accepted = 1;
            if (addr && addrlen) {
                int rc;
                if (s->is_v6) rc = write_addr6(addr, addrlen, s->remote_port, s->remote_ip6);
                else rc = write_addr(addr, addrlen, s->remote_port, s->remote_ip);
                if (rc != 0) return rc;
            }
            if (flags & 0x800) s->nonblock = 1;
            if (flags & 0x80000) s->cloexec = 1;
            return s->fd;
        }
        if (listener->net_kind == 3 && listener->net_slot >= 0) {
            sock64_net_pump();
            int child = tcp64_accept(listener->net_slot);
            if (child >= 0) {
                socket64_t *ns = alloc_sock(listener->domain, SOCK_STREAM_, 6);
                if (!ns) { tcp64_close(child); return SOCK64_EAGAIN; }
                uint32_t rip = 0; uint16_t rport = 0, lport = listener->local_port;
                uint8_t rip6[16] = {0}, lip6[16] = {0};
                if (listener->is_v6) {
                    tcp6_get_peer(child, rip6, &rport, &lport);
                    tcp6_get_local(child, lip6, &lport);
                } else {
                    tcp64_get_peer(child, &rip, &rport, &lport);
                }
                ns->state = 4;
                ns->net_kind = 1;
                ns->net_slot = child;
                ns->is_v6 = listener->is_v6;
                ns->local_port = lport;
                if (ns->is_v6) {
                    memcpy(ns->local_ip6, lip6, 16);
                    memcpy(ns->remote_ip6, rip6, 16);
                } else {
                    ns->local_ip = listener->local_ip ? listener->local_ip : eth64_get_ip();
                    ns->remote_ip = rip;
                }
                ns->remote_port = rport;
                ns->is_server_side = 1;
                ns->listen_fd = listener->fd;
                ns->accepted = 1;
                if (addr && addrlen) {
                    int wrc = ns->is_v6 ?
                        write_addr6(addr, addrlen, rport, rip6) :
                        write_addr(addr, addrlen, rport, rip);
                    if (wrc != 0) { free_sock(ns); return wrc; }
                }
                if (flags & 0x800) ns->nonblock = 1;
                if (flags & 0x80000) ns->cloexec = 1;
                return ns->fd;
            } else if (child != -11) {
                return SOCK64_EAGAIN;
            }
        }
        if (listener->nonblock) return SOCK64_EAGAIN;
        if ((uint64_t)(pit64_get_ms() - start) > 120000u) return SOCK64_EAGAIN;
        sock64_wait_sched();
    }
}

int socket64_accept(int fd, void *addr, int *addrlen)
{
    return socket64_accept_ex(fd, addr, addrlen, 0);
}

int socket64_accept4(int fd, void *addr, int *addrlen, int flags)
{
    return socket64_accept_ex(fd, addr, addrlen, flags);
}

int socket64_send(int fd, const void *buf, int len, int flags)
{
    socket64_t *s = find_sock(fd);
    if (!s) return SOCK64_EBADF;
    if (len <= 0) return 0;
    if (s->tx_closed) return SOCK64_EPIPE;
    if (s->net_kind == 1) return sock64_tcp_send_buf(s, buf, len, 1, flags);
    if (s->domain == AF_INET6_ && s->type == SOCK_DGRAM_) {
        if (s->state != 4) return SOCK64_EDESTADDRREQ;
        return sock64_udp6_send_to(s, buf, len, s->remote_ip6, s->remote_port);
    }
    if (s->domain == AF_INET_ && s->type == SOCK_DGRAM_) {
        if (s->state != 4 || s->remote_ip == 0) return SOCK64_EDESTADDRREQ;
        return sock64_udp_send_to(s, buf, len, s->remote_ip, s->remote_port);
    }
    if (!s->peer) return SOCK64_ENOTCONN;
    socket64_t *peer = s->peer;
    if (peer->rx_closed) return SOCK64_EPIPE;
    if (!peer->rx) {
        peer->rx = (uint8_t *)kmalloc(SOCK64_BUF_SIZE);
        if (!peer->rx) return SOCK64_EAGAIN;
    }
    if (peer->rx_len >= SOCK64_BUF_SIZE) return SOCK64_EAGAIN;
    uint32_t space = SOCK64_BUF_SIZE - peer->rx_len;
    uint32_t copy = (uint32_t)len < space ? (uint32_t)len : space;
    if (copy_from_user(peer->rx + peer->rx_len, buf, (size_t)copy) != 0)
        return SOCK64_EFAULT;
    peer->rx_len += copy;
    return (int)copy;
}


/* 内核缓冲区版本：writev/sendmsg 已经 copy_from_user 到 kbuf，不能再按用户指针拷贝。 */
int socket64_send_kbuf_flags(int fd, const void *buf, int len, int flags)
{
    socket64_t *s = find_sock(fd);
    if (!s) return SOCK64_EBADF;
    if (len <= 0) return 0;
    if (s->tx_closed) return SOCK64_EPIPE;
    if (s->net_kind == 1) return sock64_tcp_send_buf(s, buf, len, 0, flags);
    if (s->domain == AF_INET6_ && s->type == SOCK_DGRAM_) {
        if (s->state != 4) return SOCK64_EDESTADDRREQ;
        if (len > 1452) return SOCK64_EMSGSIZE;
        int rc6 = sock64_udp6_ensure_bound(s);
        if (rc6 != 0) return rc6;
        int r6 = udp6_sendto_sock(s->net_slot, s->remote_ip6, s->remote_port,
                                  (const uint8_t *)buf, len);
        if (r6 < 0) return r6 == -101 ? SOCK64_ENETUNREACH :
                         (r6 == -111 ? SOCK64_ECONNREFUSED : SOCK64_ENETUNREACH);
        return len;
    }
    if (s->domain == AF_INET_ && s->type == SOCK_DGRAM_) {
        if (s->state != 4 || s->remote_ip == 0) return SOCK64_EDESTADDRREQ;
        if (len > 1472) return SOCK64_EMSGSIZE;
        int rc = sock64_udp_ensure_bound(s);
        if (rc != 0) return rc;
        int r = udp64_send(s->remote_ip, s->local_port, s->remote_port,
                           (const uint8_t *)buf, len);
        return r < 0 ? SOCK64_ENETUNREACH : len;
    }
    if (!s->peer) return SOCK64_ENOTCONN;
    socket64_t *peer = s->peer;
    if (peer->rx_closed) return SOCK64_EPIPE;
    if (!peer->rx) {
        peer->rx = (uint8_t *)kmalloc(SOCK64_BUF_SIZE);
        if (!peer->rx) return SOCK64_EAGAIN;
    }
    if (peer->rx_len >= SOCK64_BUF_SIZE) return SOCK64_EAGAIN;
    uint32_t space = SOCK64_BUF_SIZE - peer->rx_len;
    uint32_t copy = (uint32_t)len < space ? (uint32_t)len : space;
    memcpy(peer->rx + peer->rx_len, buf, (size_t)copy);
    peer->rx_len += copy;
    return (int)copy;
}

int socket64_send_kbuf(int fd, const void *buf, int len)
{
    return socket64_send_kbuf_flags(fd, buf, len, 0);
}

static int socket64_recv_impl(int fd, void *buf, int len, int flags, int force_block)
{
    socket64_t *s = find_sock(fd);
    if (!s) return SOCK64_EBADF;
    if (len <= 0) return 0;
    if (s->net_kind == 1)
        return sock64_tcp_recv_buf(s, buf, len, flags, force_block);
    if (s->domain == AF_INET6_ && s->type == SOCK_DGRAM_)
        return sock64_udp6_recv_from(s, buf, len, flags, force_block, NULL, NULL);
    if (s->domain == AF_INET_ && s->type == SOCK_DGRAM_)
        return sock64_udp_recv_from(s, buf, len, flags, force_block, NULL, NULL);
    if (s->type == SOCK_STREAM_ && !s->peer &&
        (s->domain == AF_INET_ || s->domain == AF_INET6_))
        return SOCK64_ENOTCONN;
    uint64_t to_start = pit64_get_ms();
    for (;;) {
        { extern void uthread_remote_cancel_point(void);
          uthread_remote_cancel_point(); }
        if (s->rx_pos < s->rx_len) break;
        s->rx_len = 0;
        s->rx_pos = 0;
        /* 没有数据时不能返回 0：Linux 里 0 是 EOF。对端已关闭才算 EOF；
         * 非阻塞 fd 返回 -EAGAIN 让调用方等 poll，阻塞 fd（Xorg 的
         * 大请求读取）则让出/等待数据，绝不能把 EAGAIN 当断开。 */
        if (s->rx_closed || !s->peer || s->peer->tx_closed) {
            return 0;
        }
        if (!force_block && (s->nonblock || (flags & 0x40)))
            return SOCK64_EAGAIN;
        if (!force_block && s->rcvtimeo_ms > 0 &&
            (uint64_t)(pit64_get_ms() - to_start) >= (uint64_t)s->rcvtimeo_ms)
            return SOCK64_EAGAIN;
        sock64_wait_sched();
        s = find_sock(fd);
        if (!s) return SOCK64_EBADF;
    }
    uint32_t available = s->rx_len - s->rx_pos;
    uint32_t copy = (uint32_t)len < available ? (uint32_t)len : available;
    if (copy_to_user(buf, s->rx + s->rx_pos, (size_t)copy) != 0)
        return SOCK64_EFAULT;
    s->rx_pos += copy;
    if (s->rx_pos >= s->rx_len) {
        s->rx_len = 0;
        s->rx_pos = 0;
    }
    return (int)copy;
}

int socket64_recv(int fd, void *buf, int len, int flags)
{
    return socket64_recv_impl(fd, buf, len, flags, 0);
}

/* read(2) on a socket: Xorg 的 Xtrans 用 read 读大请求（XPutImage 258KB），
 * 即使 fd 设了 O_NONBLOCK，它在请求中途遇到 EAGAIN 会把客户端直接关掉。
 * read() 必须等数据到齐/EOF；libxcb 的 recvmsg 仍走非阻塞路径。 */
int socket64_recv_block(int fd, void *buf, int len, int flags)
{
    return socket64_recv_impl(fd, buf, len, flags, 1);
}

int socket64_sendto(int fd, const void *buf, int len, int flags,
                    const void *dest, int destlen)
{
    socket64_t *s = find_sock(fd);
    if (!s) return SOCK64_EBADF;
    if (s->domain == AF_INET6_ && s->type == SOCK_DGRAM_) {
        uint8_t dip6[16] = {0}; uint16_t dport6 = 0;
        if (dest && destlen > 0) {
            int rc6 = read_addr6(dest, destlen, &dport6, dip6);
            if (rc6 != 0) return rc6;
        } else if (s->state == 4) {
            memcpy(dip6, s->remote_ip6, 16); dport6 = s->remote_port;
        } else {
            return SOCK64_EDESTADDRREQ;
        }
        return sock64_udp6_send_to(s, buf, len, dip6, dport6);
    }
    if (s->domain == AF_INET_ && s->type == SOCK_DGRAM_) {
        uint32_t dip = 0; uint16_t dport = 0;
        if (dest && destlen > 0) {
            int rc = read_addr(dest, destlen, &dport, &dip);
            if (rc != 0) return rc;
        } else if (s->state == 4) {
            dip = s->remote_ip; dport = s->remote_port;
        } else {
            return SOCK64_EDESTADDRREQ;
        }
        return sock64_udp_send_to(s, buf, len, dip, dport);
    }
    (void)dest; (void)destlen;
    return socket64_send(fd, buf, len, flags);
}

int socket64_recvfrom(int fd, void *buf, int len, int flags,
                      void *src, int *srclen)
{
    socket64_t *rs = find_sock(fd);
    if (!rs) return SOCK64_EBADF;
    if (rs->domain == AF_INET6_ && rs->type == SOCK_DGRAM_)
        return sock64_udp6_recv_from(rs, buf, len, flags, 0, src, srclen);
    if (rs->domain == AF_INET_ && rs->type == SOCK_DGRAM_)
        return sock64_udp_recv_from(rs, buf, len, flags, 0, src, srclen);
    int rc = socket64_recv(fd, buf, len, flags);
    if (rc > 0 && src && srclen) {
        socket64_t *s = find_sock(fd);
        if (s && s->peer) {
            int wrc = s->is_v6 ?
                write_addr6(src, srclen, s->peer->local_port, s->peer->local_ip6) :
                write_addr(src, srclen, s->peer->local_port, s->peer->local_ip);
            if (wrc != 0) return wrc;
        }
    }
    return rc;
}

int socket64_getsockname(int fd, void *addr, int *addrlen)
{
    socket64_t *s = find_sock(fd);
    if (!s) return SOCK64_EBADF;
    if (!addr || !addrlen) return SOCK64_EFAULT;
    if (s->is_v6 || s->domain == AF_INET6_) {
        uint8_t lip6[16]; memcpy(lip6, s->local_ip6, 16);
        uint16_t lp6 = s->local_port;
        if (s->net_kind == 1 && s->net_slot >= 0) tcp6_get_local(s->net_slot, lip6, &lp6);
        return write_addr6(addr, addrlen, lp6, lip6);
    }
    uint32_t lip = s->local_ip;
    if (s->net_kind != 0 && lip == 0) lip = eth64_get_ip();
    return write_addr(addr, addrlen, s->local_port, lip);
}

int socket64_getpeername(int fd, void *addr, int *addrlen)
{
    socket64_t *s = find_sock(fd);
    if (!s) return SOCK64_EBADF;
    if (s->is_v6 || s->domain == AF_INET6_) {
        if (s->net_kind == 1 && s->net_slot >= 0 && s->state == 4) {
            if (!addr || !addrlen) return SOCK64_EFAULT;
            uint8_t rip6[16]; uint16_t rp = 0, dummy = 0;
            memcpy(rip6, s->remote_ip6, 16);
            tcp6_get_peer(s->net_slot, rip6, &rp, &dummy);
            if (!rp) rp = s->remote_port;
            return write_addr6(addr, addrlen, rp, rip6);
        }
        if (!s->peer) return SOCK64_ENOTCONN;
        if (!addr || !addrlen) return SOCK64_EFAULT;
        return write_addr6(addr, addrlen, s->peer->local_port, s->peer->local_ip6);
    }
    if (s->net_kind != 0 && s->state == 4) {
        if (!addr || !addrlen) return SOCK64_EFAULT;
        return write_addr(addr, addrlen, s->remote_port, s->remote_ip);
    }
    if (!s->peer) return SOCK64_ENOTCONN;
    if (!addr || !addrlen) return SOCK64_EFAULT;
    return write_addr(addr, addrlen, s->peer->local_port, s->peer->local_ip);
}

int socket64_socketpair(int domain, int type, int protocol, int *fds)
{
    if (domain != AF_UNIX_ && domain != AF_INET_) return SOCK64_EINVAL;
    if (type != SOCK_STREAM_ && type != SOCK_DGRAM_) return SOCK64_EINVAL;
    if (!fds) return SOCK64_EFAULT;

    int limit_hit_a = 0, limit_hit_b = 0;
    socket64_t *a = alloc_sock_ex(domain, type, protocol, &limit_hit_a);
    socket64_t *b = a ? alloc_sock_ex(domain, type, protocol, &limit_hit_b) : NULL;
    if (!a || !b) {
        if (a) free_sock(a);
        if (b) free_sock(b);
        return (limit_hit_a || limit_hit_b) ? SOCK64_EMFILE : SOCK64_EAGAIN;
    }
    a->state = 4;
    b->state = 4;
    a->local_port = alloc_port();
    b->local_port = alloc_port();
    a->peer = b;
    b->peer = a;

    int out[2];
    out[0] = a->fd;
    out[1] = b->fd;
    if (copy_to_user(fds, out, sizeof(out)) != 0) {
        free_sock(a);
        free_sock(b);
        return SOCK64_EFAULT;
    }
    return 0;
}

int socket64_shutdown(int fd, int how)
{
    socket64_t *s = find_sock(fd);
    if (!s) return SOCK64_EBADF;
    if (how < 0 || how > 2) return SOCK64_EINVAL;
    if (s->state != 4) return SOCK64_ENOTCONN;
    if (how == 0 || how == 2) s->rx_closed = 1;
    if (how == 1 || how == 2) s->tx_closed = 1;
    if (s->net_kind == 1 && s->net_slot >= 0)
        tcp64_shutdown(s->net_slot, how);
    return 0;
}

static int sock64_get_int_opt(const void *optval, int optlen, int *out)
{
    if (!optval) return SOCK64_EFAULT;
    if (optlen < (int)sizeof(int)) return SOCK64_EINVAL;
    if (copy_from_user(out, optval, sizeof(int)) != 0) return SOCK64_EFAULT;
    return 0;
}

/* 按用户传入的 *optlen 截断拷贝，并把真实选项长度写回 *optlen（Linux 语义）。 */
static int sock64_put_opt(void *optval, int *optlen, const void *data, int len)
{
    int ulen = 0;
    if (!optval || !optlen) return SOCK64_EFAULT;
    if (copy_from_user(&ulen, optlen, sizeof(int)) != 0) return SOCK64_EFAULT;
    if (ulen < 0) ulen = 0;
    int n = ulen < len ? ulen : len;
    if (n > 0 && copy_to_user(optval, data, (size_t)n) != 0) return SOCK64_EFAULT;
    if (copy_to_user(optlen, &len, sizeof(int)) != 0) return SOCK64_EFAULT;
    return 0;
}

int socket64_setsockopt(int fd, int level, int optname, const void *optval, int optlen)
{
    socket64_t *s = find_sock(fd);
    if (!s) return SOCK64_EBADF;
    int v = 0;
    int orc;
    if (level == 1 /* SOL_SOCKET */) {
        switch (optname) {
            case 2:  /* SO_REUSEADDR */
            case 15: /* SO_REUSEPORT */
                orc = sock64_get_int_opt(optval, optlen, &v);
                if (orc != 0) return orc;
                s->reuseaddr = v ? 1 : 0;
                return 0;
            case 4:  /* SO_ERROR 只允许 getsockopt 读取，Linux setsockopt 返回 ENOPROTOOPT */
                return SOCK64_ENOPROTOOPT;
            case 6:  /* SO_BROADCAST */
                orc = sock64_get_int_opt(optval, optlen, &v);
                if (orc != 0) return orc;
                s->broadcast = v ? 1 : 0;
                return 0;
            case 9:  /* SO_KEEPALIVE */
                orc = sock64_get_int_opt(optval, optlen, &v);
                if (orc != 0) return orc;
                s->keepalive = v ? 1 : 0;
                return 0;
            case 7:  /* SO_SNDBUF */
                orc = sock64_get_int_opt(optval, optlen, &v);
                if (orc != 0) return orc;
                s->sndbuf = v > 0 ? v : 32768;
                return 0;
            case 8:  /* SO_RCVBUF */
                orc = sock64_get_int_opt(optval, optlen, &v);
                if (orc != 0) return orc;
                s->rcvbuf = v > 0 ? v : 65536;
                return 0;
            case 20: /* SO_RCVTIMEO */
            case 21: /* SO_SNDTIMEO */ {
                /* x86_64 Linux: struct timeval = { int64 tv_sec; int64 tv_usec; } 16 字节 */
                if (!optval) return SOCK64_EFAULT;
                if (optlen < 16) return SOCK64_EINVAL;
                int64_t tv[2] = {0, 0};
                if (copy_from_user(tv, optval, 16) != 0) return SOCK64_EFAULT;
                if (tv[0] < 0 || tv[1] < 0 || tv[1] >= 1000000) return SOCK64_EINVAL;
                int64_t ms = tv[0] > 600 ? 600000 : tv[0] * 1000 + (tv[1] + 999) / 1000;
                if (ms > 600000) ms = 600000;
                if (optname == 20) s->rcvtimeo_ms = (int)ms;
                else s->sndtimeo_ms = (int)ms;
                return 0;
            }
            case 13: { /* SO_LINGER：struct linger { int l_onoff; int l_linger; } */
                if (!optval) return SOCK64_EFAULT;
                if (optlen < 8) return SOCK64_EINVAL;
                int lv[2] = {0, 0};
                if (copy_from_user(lv, optval, 8) != 0) return SOCK64_EFAULT;
                s->linger_onoff = lv[0] ? 1 : 0;
                s->linger_sec = lv[1] < 0 ? 0 : lv[1];
                return 0;
            }
            default:
                return 0;   /* 宽容处理未实现选项，避免 cur/Steam 初始化失败 */
        }
    }
    if (level == 6 /* IPPROTO_TCP */) {
        if (optname == 1 /* TCP_NODELAY */) {
            orc = sock64_get_int_opt(optval, optlen, &v);
            if (orc != 0) return orc;
            s->nodelay = v ? 1 : 0;
            if (s->net_kind == 1 && s->net_slot >= 0)
                tcp64_set_nodelay(s->net_slot, s->nodelay);
            return 0;
        }
        if (optname == 2 /* TCP_MAXSEG */) {
            orc = sock64_get_int_opt(optval, optlen, &v);
            if (orc != 0) return orc;
            return 0;
        }
        return 0;   /* keepalive 参数等作为可调参数接受 */
    }
    /* IPPROTO_IP: TTL/TOS/ADD_MEMBERSHIP 等：接受并忽略/记录 */
    return 0;
}

int socket64_getsockopt(int fd, int level, int optname, void *optval, int *optlen)
{
    socket64_t *s = find_sock(fd);
    if (!s) return SOCK64_EBADF;
    if (!optval || !optlen) return SOCK64_EFAULT;
    int val = 0;
    if (level == 1) {
        switch (optname) {
            case 2:  val = s->reuseaddr; break;
            case 3:  val = s->type; break;
            case 4:  /* SO_ERROR：取走并清零非阻塞 connect 失败/待处理错误 */
                if (s->connecting) (void)sock64_connect_progress(s);
                if (s->connect_errno) {
                    val = s->connect_errno;
                    s->connect_errno = 0;
                } else if (s->net_kind == 1 && s->net_slot >= 0) {
                    val = tcp64_take_error(s->net_slot);
                } else if (s->net_kind == 2 && s->net_slot >= 0) {
                    if (s->is_v6) val = udp6_take_error(s->net_slot);
                    else val = udp64_take_error(s->net_slot);
                }
                break;
            case 6:  val = s->broadcast; break;
            case 7:  val = s->sndbuf > 0 ? s->sndbuf : 32768; break;
            case 8:  val = s->rcvbuf > 0 ? s->rcvbuf : 65536; break;
            case 9:  val = s->keepalive; break;
            case 15: val = s->reuseaddr; break;
            case 13: {
                int lv[2];
                lv[0] = s->linger_onoff; lv[1] = s->linger_sec;
                return sock64_put_opt(optval, optlen, lv, 8);
            }
            case 20:
            case 21: {
                int ms = (optname == 20) ? s->rcvtimeo_ms : s->sndtimeo_ms;
                int64_t tv[2];
                tv[0] = ms / 1000; tv[1] = (ms % 1000) * 1000;
                return sock64_put_opt(optval, optlen, tv, 16);
            }
            case 30: val = (s->state == 3) ? 1 : 0; break;  /* SO_ACCEPTCONN */
            case 38: val = s->protocol ? s->protocol : (s->type == SOCK_DGRAM_ ? 17 : 6); break;
            case 39: val = s->domain; break;
            default: val = 0; break;
        }
    } else if (level == 6) {
        if (optname == 1) val = s->nodelay;
        else if (optname == 2) val = 1460;
        else val = 0;
    } else {
        val = 64; /* IP_TTL */
    }
    return sock64_put_opt(optval, optlen, &val, sizeof(int));
}

int socket64_is_socket(int fd)
{
    return find_sock(fd) != NULL;
}

int socket64_get_nonblock(int fd)
{
    socket64_t *s = find_sock(fd);
    return s ? s->nonblock : 0;
}

int socket64_set_nonblock(int fd, int nb)
{
    socket64_t *s = find_sock(fd);
    if (!s) return SOCK64_EBADF;
    s->nonblock = nb ? 1 : 0;
    return 0;
}

int socket64_get_cloexec(int fd)
{
    socket64_t *s = find_sock(fd);
    return s ? s->cloexec : 0;
}

int socket64_set_cloexec(int fd, int v)
{
    socket64_t *s = find_sock(fd);
    if (!s) return SOCK64_EBADF;
    s->cloexec = v ? 1 : 0;
    return 0;
}

int socket64_close(int fd)
{
    socket64_t *s = find_sock(fd);
    if (!s) return SOCK64_EBADF;
    free_sock(s);
    return 0;
}


/* poll/epoll 就绪位：bit0=可读 bit2=可写 bit4=挂断。 */
int socket64_poll_events(int fd)
{
    socket64_t *s = find_sock(fd);
    if (!s) return 0;
    if (s->connecting) {
        int pr = sock64_connect_progress(s);
        if (pr == 0) return 4;                 /* 握手完成：可写 */
        if (pr == -SOCK64_EINPROGRESS) return 0;
        return 4 | 8 | 16;                     /* 失败：可写 + 错误 + 挂断 */
    }
    if (s->connect_errno && s->state == 1) return 4 | 8 | 16;
    if (s->net_kind == 1 || s->net_kind == 2 || s->net_kind == 3)
        sock64_net_pump();
    if (s->net_kind == 1) {
        int st = tcp64_get_state(s->net_slot);
        static int sd=0;
        if (0 && sd < 8) { sd++;
            vga_printf("[SOCKDBG] fd=%d conn=%d st=%d slot=%d tst=%d pend=%d can=%d err=%d\n", fd, s->connecting, s->state, s->net_slot, st, tcp64_pending(s->net_slot), tcp64_can_send(s->net_slot), s->connect_errno);
        }
        int rev = 0;
        if (tcp64_pending(s->net_slot) > 0) rev |= 1;
        if ((st == 4 || st == 7) && !s->tx_closed && tcp64_can_send(s->net_slot)) rev |= 4;
        if (st == 7 || st == 5 || st == 6 || st == 8 || st == 9 || st == 10)
            rev |= 1 | 16;
        if (st == 0) rev |= 1 | 16;
        return rev;
    }
    if ((s->domain == AF_INET_ || s->domain == AF_INET6_) && s->type == SOCK_DGRAM_) {
        int rev = 4;   /* UDP 默认可写 */
        if (s->net_kind == 2 && s->net_slot >= 0) {
            int pend = s->is_v6 ? udp6_pending(s->net_slot) : udp64_pending(s->net_slot);
            if (pend > 0) rev |= 1;
        }
        return rev;
    }
    if (s->state == 3) {
        /* listening: 本机 loopback 队列或真实协议栈 accept 队列非空即 POLLIN */
        for (int i = 0; i < SOCK64_MAX; i++) {
            socket64_t *c = &g_socks[i];
            if (c->used && c->is_server_side && !c->accepted && c->listen_fd == s->fd)
                return 1;
        }
        if (s->net_kind == 3 && s->net_slot >= 0 && tcp64_listener_pending(s->net_slot) > 0)
            return 1;
        return 0;
    }
    if (s->state == 4) {
        int rev = 0;
        if (s->rx_pos < s->rx_len) rev |= 1;
        if (s->rx_closed || !s->peer || s->peer->tx_closed) rev |= 16;
        /* 只有对端接收环真的有空间才报可写。以前无条件报 POLLOUT：
         * glXSwapBuffers 发送大帧时环满，libxcb 每次 poll 都立刻返回可写，
         * 然后 write 又 EAGAIN，客户端在用户态/系统调用间空转，Xorg 永远
         * 得不到机会 drain，首帧 swap 卡死（x176）。 */
        if (!s->tx_closed && s->peer && !s->peer->rx_closed &&
            s->peer->rx_len < SOCK64_BUF_SIZE)
            rev |= 4;
        return rev;
    }
    return 0;
}

int socket64_get_count(void)
{
    ensure_init();
    int n = 0;
    for (int i = 0; i < SOCK64_MAX; i++) if (g_socks[i].used) n++;
    return n;
}
