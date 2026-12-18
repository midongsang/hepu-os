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

/* 真实网卡协议栈（net64）桥接入口。AF_INET 客户端 socket 走这里；
 * AF_UNIX 与本地监听端口仍走本文件的 loopback 实现。 */
extern int tcp64_connect(uint32_t remote_ip, uint16_t remote_port, uint16_t local_port);
extern int tcp64_send(int sock, const uint8_t *data, int length);
extern int tcp64_recv(int sock, uint8_t *buffer, int max_len);
extern int tcp64_release(int sock);
extern int tcp64_get_state(int sock);
extern int tcp64_pending(int sock);
extern int udp64_bind(uint16_t port);
extern int udp64_unbind(int sock);
extern int udp64_send(uint32_t dst_ip, uint16_t src_port, uint16_t dst_port,
                      const uint8_t *data, int data_len);
extern int udp64_recv(int sock, uint8_t *buffer, int max_len,
                      uint32_t *src_ip, uint16_t *src_port);
extern int udp64_pending(int sock);
extern void net64_poll(void);
extern uint32_t eth64_get_ip(void);
extern uint64_t pit64_get_ms(void);

#define SOCK64_MAX       32
#define SOCK64_BUF_SIZE  524288
#define AF_INET_        2
#define AF_UNIX_        1
#define SOCK_STREAM_    1
#define SOCK_DGRAM_     2

#define SOCK64_EBADF    (-9)
#define SOCK64_EFAULT   (-14)
#define SOCK64_EINVAL   (-22)
#define SOCK64_ENOTCONN (-107)
#define SOCK64_EAGAIN   (-11)
#define SOCK64_ECONNREFUSED (-111)
#define SOCK64_ETIMEDOUT (-110)
#define SOCK64_EPIPE    (-32)
#define SOCK64_EADDRINUSE (-98)
#define SOCK64_EDESTADDRREQ (-89)
#define SOCK64_ENETUNREACH (-101)
#define SOCK64_EMSGSIZE (-90)

typedef struct socket64 {
    int used;
    int fd;
    int domain;
    int type;
    int protocol;
    int state;              /* 1=open 2=bound 3=listening 4=connected */
    uint16_t local_port;
    uint32_t local_ip;
    uint16_t remote_port;
    uint32_t remote_ip;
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
    int net_kind;           /* 0=loopback 1=TCP(net64) 2=UDP(net64) */
    int net_slot;           /* tcp64 连接下标 / udp64 槽位 */
} socket64_t;

static socket64_t g_socks[SOCK64_MAX];
static int g_inited;
static int g_next_fd;
static uint16_t g_next_ephemeral;

static void ensure_init(void)
{
    if (g_inited) return;
    memset(g_socks, 0, sizeof(g_socks));
    g_next_fd = 1024;   /* 与文件 fd 区（3..255）分开，避免 fd 号相撞 */
    g_next_ephemeral = 40000;
    g_inited = 1;
}

int socket64_init(void)
{
    ensure_init();
    return 0;
}

static socket64_t *find_sock(int fd)
{
    ensure_init();
    for (int i = 0; i < SOCK64_MAX; i++) {
        if (g_socks[i].used && g_socks[i].fd == fd) return &g_socks[i];
    }
    return NULL;
}

static socket64_t *alloc_sock(int domain, int type, int protocol)
{
    ensure_init();
    /* fd 号在 1024..2047 之间找空号复用；g_next_fd 只增不减会在长时间
     * 运行（桌面/登录/steamcmd 多次 fork）后越过 RLIMIT_NOFILE 上限，
     * 导致后续 socket() 全部 EAGAIN。 */
    int newfd = -1;
    for (int try = 0; try < 1024; try++) {
        int cand = 1024 + ((g_next_fd - 1024 + try) & 1023);
        int used = 0;
        for (int j = 0; j < SOCK64_MAX; j++)
            if (g_socks[j].used && g_socks[j].fd == cand) { used = 1; break; }
        if (!used) { newfd = cand; g_next_fd = cand + 1; break; }
    }
    if (newfd < 0) return NULL;
    for (int i = 0; i < SOCK64_MAX; i++) {
        if (g_socks[i].used) continue;
        memset(&g_socks[i], 0, sizeof(g_socks[i]));
        /* 接收环按需分配（见 send）：监听/未收发 socket 不占 512KB。 */
        g_socks[i].used = 1;
        g_socks[i].fd = newfd;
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

static void free_sock(socket64_t *s)
{
    if (!s) return;
    if (s->net_kind == 1 && s->net_slot >= 0) tcp64_release(s->net_slot);
    else if (s->net_kind == 2 && s->net_slot >= 0) udp64_unbind(s->net_slot);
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
    if (!uaddr || addrlen < 8) return SOCK64_EINVAL;
    int n = addrlen > 16 ? 16 : addrlen;
    memset(a, 0, sizeof(a));
    if (copy_from_user(a, uaddr, (size_t)n) != 0) return SOCK64_EFAULT;
    if (a[0] != AF_INET_ && a[0] != AF_UNIX_) return SOCK64_EINVAL;
    *port = (uint16_t)(((uint16_t)a[2] << 8) | a[3]);
    *ip = ((uint32_t)a[4] << 24) | ((uint32_t)a[5] << 16) |
          ((uint32_t)a[6] << 8) | a[7];
    return 0;
}

static int write_addr(void *uaddr, int *uaddrlen, uint16_t port, uint32_t ip)
{
    uint8_t a[16];
    int len = 16;
    if (!uaddr || !uaddrlen) return SOCK64_EINVAL;
    memset(a, 0, sizeof(a));
    a[0] = AF_INET_;
    a[1] = 0;
    a[2] = (uint8_t)(port >> 8);
    a[3] = (uint8_t)port;
    a[4] = (uint8_t)(ip >> 24);
    a[5] = (uint8_t)(ip >> 16);
    a[6] = (uint8_t)(ip >> 8);
    a[7] = (uint8_t)ip;
    if (copy_to_user(uaddr, a, sizeof(a)) != 0) return SOCK64_EFAULT;
    if (copy_to_user(uaddrlen, &len, sizeof(int)) != 0) return SOCK64_EFAULT;
    return 0;
}

/* ---------------- net64 真实协议栈桥接辅助 ---------------- */

static void sock64_wait_sched(void)
{
    extern int process64_current_is_idle(void);
    if (process64_current_is_idle()) {
        __asm__ volatile("sti; hlt; cli" ::: "memory");
    } else {
        __asm__ volatile("sti" ::: "memory");
        { extern void process64_yield(void); process64_yield(); }
    }
}

static void sock64_net_pump(void)
{
    for (int i = 0; i < 8; i++) net64_poll();
}

/* 保证 UDP socket 已在 udp64 端口表里绑定（首次 connect/send/recv 时懒绑定）。 */
static int sock64_udp_ensure_bound(socket64_t *s)
{
    if (s->net_kind == 2 && s->net_slot >= 0) return 0;
    uint16_t fixed = s->local_port;
    for (int attempt = 0; attempt < 128; attempt++) {
        uint16_t p = (attempt == 0 && fixed != 0) ? fixed : alloc_port();
        int slot = udp64_bind(p);
        if (slot >= 0) {
            s->local_port = p;
            s->local_ip = eth64_get_ip();
            s->net_slot = slot;
            s->net_kind = 2;
            return 0;
        }
        if (attempt == 0 && fixed != 0) return SOCK64_EADDRINUSE;
    }
    return SOCK64_EAGAIN;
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
    int r = udp64_send(dst_ip, s->local_port, dst_port, kb, len);
    if (r < 0) return -5;                    /* EIO */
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
    for (;;) {
        sock64_net_pump();
        uint32_t sip = 0; uint16_t sport = 0;
        int r = udp64_recv(s->net_slot, kb, len, &sip, &sport);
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
        if ((uint64_t)(pit64_get_ms() - start) > 10000u) return SOCK64_EAGAIN;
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

    uint64_t start = pit64_get_ms();
    __asm__ volatile("sti" ::: "memory");
    for (;;) {
        sock64_net_pump();
        int st = tcp64_get_state(slot);
        if (st == 4) { s->state = 4; return 0; }
        if (st == 0) {
            tcp64_release(slot);
            s->net_kind = 0; s->net_slot = -1;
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
static int sock64_tcp_send_buf(socket64_t *s, const void *buf, int len, int from_user)
{
    if (len <= 0) return 0;
    uint8_t kb[1200];
    int sent = 0;
    while (sent < len) {
        int n = len - sent;
        if (n > 1200) n = 1200;
        if (tcp64_get_state(s->net_slot) != 4) return sent > 0 ? sent : SOCK64_EPIPE;
        if (from_user) {
            if (copy_from_user(kb, (const uint8_t *)buf + sent, (size_t)n) != 0)
                return SOCK64_EFAULT;
        } else {
            memcpy(kb, (const uint8_t *)buf + sent, (size_t)n);
        }
        int r = tcp64_send(s->net_slot, kb, n);
        if (r <= 0) return sent > 0 ? sent : -5;
        sent += n;
        sock64_net_pump();
    }
    return sent;
}

/* 真实 TCP 接收。先取 tcp64 接收环；为空时阻塞（或非阻塞返回 EAGAIN）
 * 并持续泵网卡。对端 FIN 且缓冲取尽后返回 0（EOF）。 */
static int sock64_tcp_recv_buf(socket64_t *s, void *ubuf, int len, int flags, int force_block)
{
    if (len <= 0) return 0;
    /* steamcmd 等程序传入 64KB 级接收缓冲；旧实现硬截成 4KB，导致每个
     * 4KB 就返回用户态一轮（收包/窗口更新/应用循环开销放大 16 倍）。
     * 内核栈只有 64KB，改用 kmalloc 临时缓冲，上限 64KB。 */
    if (len > 65536) len = 65536;
    uint8_t *kb = (uint8_t *)kmalloc((size_t)len);
    if (!kb) return SOCK64_EAGAIN;
    uint64_t start = pit64_get_ms();
    int ret = SOCK64_EAGAIN;
    for (;;) {
        sock64_net_pump();
        int r = tcp64_recv(s->net_slot, kb, len);
        if (r > 0) {
            if (copy_to_user(ubuf, kb, (size_t)r) != 0) ret = SOCK64_EFAULT;
            else ret = r;
            break;
        }
        if (r < 0) { ret = 0; break; }
        int st = tcp64_get_state(s->net_slot);
        if (st != 4 && st != 2) {
            /* 状态机已离开 ESTABLISHED（对端 FIN/超时释放）；再查一次缓冲
             * 防止 FIN 与最后一段数据同包到达时丢正文。 */
            r = tcp64_recv(s->net_slot, kb, len);
            if (r > 0) {
                if (copy_to_user(ubuf, kb, (size_t)r) != 0) ret = SOCK64_EFAULT;
                else ret = r;
            } else ret = 0;
            break;
        }
        int should_block = force_block || (!s->nonblock && !(flags & 0x40));
        if (!should_block) { ret = SOCK64_EAGAIN; break; }
        if (!force_block && (uint64_t)(pit64_get_ms() - start) > 15000u) {
            ret = SOCK64_EAGAIN; break;
        }
        sock64_wait_sched();
    }
    kfree(kb);
    return ret;
}

int socket64_socket(int domain, int type, int protocol)
{
    if (domain != AF_INET_ && domain != AF_UNIX_) return SOCK64_EINVAL;
    /* Linux 允许把 SOCK_NONBLOCK/SOCK_CLOEXEC 或进 type（glibc 默认这么干，
     * Xorg 的 _XSERVTransSocketCreate 就是 socket(PF_LOCAL, SOCK_STREAM|SOCK_CLOEXEC)）。
     * 必须先剥掉这两位再判类型，否则直接 EINVAL → "Unable to open socket"。 */
    int base_type = type & 0xF;
    if (base_type != SOCK_STREAM_ && base_type != SOCK_DGRAM_) return SOCK64_EINVAL;
    if (protocol != 0 && protocol != 6 && protocol != 17) return SOCK64_EINVAL;
    type = base_type;
    socket64_t *s = alloc_sock(domain, type, protocol);
    if (!s) return SOCK64_EAGAIN;
    return s->fd;
}

int socket64_bind(int fd, const void *addr, int addrlen)
{
    socket64_t *s = find_sock(fd);
    if (!s) return SOCK64_EBADF;
    if (s->state != 1) return SOCK64_EINVAL;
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
    s->local_port = port ? port : alloc_port();   /* Linux bind(0) 由内核分配临时端口 */
    s->local_ip = ip;
    s->state = 2;
    return 0;
}

int socket64_listen(int fd, int backlog)
{
    socket64_t *s = find_sock(fd);
    if (!s) return SOCK64_EBADF;
    if (s->type != SOCK_STREAM_) return SOCK64_EINVAL;
    if (s->state != 1 && s->state != 2) return SOCK64_EINVAL;
    s->backlog = backlog > 0 ? backlog : 1;
    s->state = 3;
    return 0;
}

int socket64_connect(int fd, const void *addr, int addrlen)
{
    socket64_t *s = find_sock(fd);
    if (!s) return SOCK64_EBADF;
    if (s->state != 1 && s->state != 2) return SOCK64_EINVAL;
    uint16_t port; uint32_t ip;
    int rc = read_addr(addr, addrlen, &port, &ip);
    if (rc != 0) return rc;

    /* AF_INET SOCK_DGRAM：直接走 net64 UDP（glibc DNS 解析走这里）。 */
    if (s->domain == AF_INET_ && s->type == SOCK_DGRAM_) {
        if (port == 0) return SOCK64_EINVAL;
        s->remote_ip = ip;
        s->remote_port = port;
        int brc = sock64_udp_ensure_bound(s);
        if (brc != 0) return brc;
        s->state = 4;
        return 0;
    }

    socket64_t *listener = NULL;
    for (int i = 0; i < SOCK64_MAX; i++) {
        if (g_socks[i].used && g_socks[i].state == 3 &&
            g_socks[i].local_port == port &&
            g_socks[i].domain == s->domain) {
            listener = &g_socks[i];
            break;
        }
    }
    if (!listener) {
        if (s->domain == AF_INET_)
            return sock64_tcp_connect_real(s, ip, port);
        return SOCK64_ECONNREFUSED;
    }

    socket64_t *server = alloc_sock(s->domain, s->type, s->protocol);
    if (!server) return SOCK64_EAGAIN;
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
    s->local_ip = 0;
    s->remote_port = port;
    s->remote_ip = ip;
    s->peer = server;
    s->state = 4;
    return 0;
}

int socket64_accept(int fd, void *addr, int *addrlen)
{
    socket64_t *listener = find_sock(fd);
    if (!listener) return SOCK64_EBADF;
    if (listener->state != 3) return SOCK64_EINVAL;

    for (int i = 0; i < SOCK64_MAX; i++) {
        socket64_t *s = &g_socks[i];
        if (!s->used || !s->is_server_side || s->accepted) continue;
        if (s->listen_fd != listener->fd) continue;
        s->accepted = 1;
        if (addr && addrlen) {
            int rc = write_addr(addr, addrlen, s->remote_port, s->remote_ip);
            if (rc != 0) return rc;
        }
        return s->fd;
    }
    return SOCK64_EAGAIN;
}

int socket64_send(int fd, const void *buf, int len, int flags)
{
    (void)flags;
    socket64_t *s = find_sock(fd);
    if (!s) return SOCK64_EBADF;
    if (len <= 0) return 0;
    if (s->tx_closed) return SOCK64_EBADF;
    if (s->net_kind == 1) return sock64_tcp_send_buf(s, buf, len, 1);
    if (s->domain == AF_INET_ && s->type == SOCK_DGRAM_) {
        if (s->state != 4 || s->remote_ip == 0) return SOCK64_EDESTADDRREQ;
        return sock64_udp_send_to(s, buf, len, s->remote_ip, s->remote_port);
    }
    if (!s->peer) return SOCK64_ENOTCONN;
    socket64_t *peer = s->peer;
    if (peer->rx_closed) return SOCK64_EBADF;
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


/* 内核缓冲区版本：writev 已经 copy_from_user 到 kbuf，不能再按用户指针拷贝。 */
int socket64_send_kbuf(int fd, const void *buf, int len)
{
    socket64_t *s = find_sock(fd);
    if (!s) return SOCK64_EBADF;
    if (len <= 0) return 0;
    if (s->tx_closed) return SOCK64_EBADF;
    if (s->net_kind == 1) return sock64_tcp_send_buf(s, buf, len, 0);
    if (s->domain == AF_INET_ && s->type == SOCK_DGRAM_) {
        if (s->state != 4 || s->remote_ip == 0) return SOCK64_EDESTADDRREQ;
        if (len > 1472) return SOCK64_EMSGSIZE;
        int rc = sock64_udp_ensure_bound(s);
        if (rc != 0) return rc;
        int r = udp64_send(s->remote_ip, s->local_port, s->remote_port,
                           (const uint8_t *)buf, len);
        return r < 0 ? -5 : len;
    }
    if (!s->peer) return SOCK64_ENOTCONN;
    socket64_t *peer = s->peer;
    if (peer->rx_closed) return SOCK64_EBADF;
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

static int socket64_recv_impl(int fd, void *buf, int len, int flags, int force_block)
{
    socket64_t *s = find_sock(fd);
    if (!s) return SOCK64_EBADF;
    if (len <= 0) return 0;
    if (s->net_kind == 1)
        return sock64_tcp_recv_buf(s, buf, len, flags, force_block);
    if (s->domain == AF_INET_ && s->type == SOCK_DGRAM_)
        return sock64_udp_recv_from(s, buf, len, flags, force_block, NULL, NULL);
    for (;;) {
        if (s->rx_pos < s->rx_len) break;
        s->rx_len = 0;
        s->rx_pos = 0;
        /* 没有数据时不能返回 0：Linux 里 0 是 EOF。对端已关闭才算 EOF；
         * 非阻塞 fd 返回 -EAGAIN 让调用方等 poll，阻塞 fd（Xorg 的
         * 大请求读取）则让出/等待数据，绝不能把 EAGAIN 当断开。 */
        if (s->rx_closed || !s->peer || s->peer->tx_closed) return 0;
        if (!force_block && (s->nonblock || (flags & 0x40)))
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
    if (rs->domain == AF_INET_ && rs->type == SOCK_DGRAM_)
        return sock64_udp_recv_from(rs, buf, len, flags, 0, src, srclen);
    int rc = socket64_recv(fd, buf, len, flags);
    if (rc > 0 && src && srclen) {
        socket64_t *s = find_sock(fd);
        if (s && s->peer) {
            int wrc = write_addr(src, srclen, s->peer->local_port, s->peer->local_ip);
            if (wrc != 0) return wrc;
        }
    }
    return rc;
}

int socket64_getsockname(int fd, void *addr, int *addrlen)
{
    socket64_t *s = find_sock(fd);
    if (!s) return SOCK64_EBADF;
    if (!addr || !addrlen) return SOCK64_EINVAL;
    uint32_t lip = s->local_ip;
    if (s->net_kind != 0 && lip == 0) lip = eth64_get_ip();
    return write_addr(addr, addrlen, s->local_port, lip);
}

int socket64_getpeername(int fd, void *addr, int *addrlen)
{
    socket64_t *s = find_sock(fd);
    if (!s) return SOCK64_EBADF;
    if (s->net_kind != 0 && s->state == 4) {
        if (!addr || !addrlen) return SOCK64_EINVAL;
        return write_addr(addr, addrlen, s->remote_port, s->remote_ip);
    }
    if (!s->peer) return SOCK64_ENOTCONN;
    if (!addr || !addrlen) return SOCK64_EINVAL;
    return write_addr(addr, addrlen, s->peer->local_port, s->peer->local_ip);
}

int socket64_socketpair(int domain, int type, int protocol, int *fds)
{
    if (domain != AF_UNIX_ && domain != AF_INET_) return SOCK64_EINVAL;
    if (type != SOCK_STREAM_ && type != SOCK_DGRAM_) return SOCK64_EINVAL;
    if (!fds) return SOCK64_EFAULT;

    socket64_t *a = alloc_sock(domain, type, protocol);
    socket64_t *b = alloc_sock(domain, type, protocol);
    if (!a || !b) {
        if (a) free_sock(a);
        if (b) free_sock(b);
        return SOCK64_EAGAIN;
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
    if (how == 0 || how == 2) s->rx_closed = 1;
    if (how == 1 || how == 2) s->tx_closed = 1;
    return 0;
}

int socket64_setsockopt(int fd, int level, int optname, const void *optval, int optlen)
{
    (void)level; (void)optname; (void)optval; (void)optlen;
    if (!find_sock(fd)) return SOCK64_EBADF;
    return 0;
}

int socket64_getsockopt(int fd, int level, int optname, void *optval, int *optlen)
{
    (void)level; (void)optname;
    if (!find_sock(fd)) return SOCK64_EBADF;
    if (optval && optlen) {
        int zero = 0;
        if (copy_to_user(optval, &zero, sizeof(int)) != 0) return SOCK64_EFAULT;
        int four = 4;
        if (copy_to_user(optlen, &four, sizeof(int)) != 0) return SOCK64_EFAULT;
    }
    return 0;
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
    if (s->net_kind == 1) {
        int st = tcp64_get_state(s->net_slot);
        int rev = 0;
        if (tcp64_pending(s->net_slot) > 0) rev |= 1;
        if (st == 4) rev |= 4;
        if (st != 4 && st != 2) rev |= 1 | 16;
        return rev;
    }
    if (s->domain == AF_INET_ && s->type == SOCK_DGRAM_) {
        int rev = 4;   /* UDP 默认可写 */
        if (s->net_kind == 2 && s->net_slot >= 0 && udp64_pending(s->net_slot) > 0)
            rev |= 1;
        return rev;
    }
    if (s->state == 3) {
        /* listening: 有未 accept 的 server-side 连接即 POLLIN */
        for (int i = 0; i < SOCK64_MAX; i++) {
            socket64_t *c = &g_socks[i];
            if (c->used && c->is_server_side && !c->accepted && c->listen_fd == s->fd)
                return 1;
        }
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
