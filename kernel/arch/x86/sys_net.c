/* ============================================================================
 * 赫普OS - 网络系统调用（从syscall.c拆分）
 * ========================================================================== */

#include <stdint.h>
#include "types.h"
#include "syscall.h"
#include "socket.h"
#include "vga.h"
#include "string.h"
#include "process.h"
#include "tcp.h"

u32 sys_socket(u32 domain, u32 type, u32 protocol, u32 arg4)
{
    (void)domain; (void)type; (void)protocol; (void)arg4;
    extern int sys_socket_impl(int domain, int type, int protocol);
    return (u32)sys_socket_impl(domain, type, protocol);
}

u32 sys_bind(u32 fd, u32 addr_ptr, u32 addrlen, u32 arg4)
{
    (void)fd; (void)addrlen; (void)arg4;
    /* V7.79安全修复: 用户指针校验（漏洞C全覆盖） */
    extern int user_ptr_valid(const void *ptr, uint32_t size);
    if (addr_ptr && !user_ptr_valid((void *)addr_ptr, sizeof(sockaddr_in_t))) {
        vga_printf("[NET] sys_bind: invalid addr ptr 0x%x\n", addr_ptr);
        return (u32)-1;
    }
    extern int sys_bind_impl(int fd, sockaddr_in_t *addr);
    return (u32)sys_bind_impl(fd, (sockaddr_in_t *)addr_ptr);
}

u32 sys_listen(u32 fd, u32 backlog, u32 arg3, u32 arg4)
{
    (void)fd; (void)backlog; (void)arg3; (void)arg4;
    extern int sys_listen_impl(int fd, int backlog);
    return (u32)sys_listen_impl(fd, backlog);
}

u32 sys_accept(u32 fd, u32 addr_ptr, u32 addrlen_ptr, u32 arg4)
{
    (void)fd; (void)addrlen_ptr; (void)arg4;
    /* V7.79安全修复: 用户指针校验（漏洞C全覆盖） */
    extern int user_ptr_valid(const void *ptr, uint32_t size);
    if (addr_ptr && !user_ptr_valid((void *)addr_ptr, sizeof(sockaddr_in_t))) {
        vga_printf("[NET] sys_accept: invalid addr ptr 0x%x\n", addr_ptr);
        return (u32)-1;
    }
    extern int sys_accept_impl(int fd, sockaddr_in_t *addr);
    return (u32)sys_accept_impl(fd, (sockaddr_in_t *)addr_ptr);
}

u32 sys_connect(u32 fd, u32 addr_ptr, u32 addrlen, u32 arg4)
{
    (void)fd; (void)addrlen; (void)arg4;
    /* V7.79安全修复: 用户指针校验（漏洞C全覆盖） */
    extern int user_ptr_valid(const void *ptr, uint32_t size);
    if (addr_ptr && !user_ptr_valid((void *)addr_ptr, sizeof(sockaddr_in_t))) {
        vga_printf("[NET] sys_connect: invalid addr ptr 0x%x\n", addr_ptr);
        return (u32)-1;
    }
    extern int sys_connect_impl(int fd, sockaddr_in_t *addr);
    return (u32)sys_connect_impl(fd, (sockaddr_in_t *)addr_ptr);
}

u32 sys_send(u32 fd, u32 buf_ptr, u32 len, u32 flags)
{
    (void)fd; (void)flags;
    /* V7.78安全修复: 用户指针校验（漏洞C家族） */
    extern int user_ptr_valid(const void *ptr, uint32_t size);
    if (len > 0 && !user_ptr_valid((const void *)buf_ptr, len)) {
        vga_printf("[NET] sys_send: invalid user ptr 0x%x len %d\n", buf_ptr, len);
        return (u32)-1;
    }
    extern int sys_send_impl(int fd, const void *buf, u32 len, int flags);
    return (u32)sys_send_impl(fd, (const void *)buf_ptr, len, flags);
}

u32 sys_recv(u32 fd, u32 buf_ptr, u32 len, u32 flags)
{
    (void)fd; (void)flags;
    /* V7.78安全修复: 用户指针校验（漏洞C家族） */
    extern int user_ptr_valid(const void *ptr, uint32_t size);
    if (len > 0 && !user_ptr_valid((void *)buf_ptr, len)) {
        vga_printf("[NET] sys_recv: invalid user ptr 0x%x len %d\n", buf_ptr, len);
        return (u32)-1;
    }
    extern int sys_recv_impl(int fd, void *buf, u32 len, int flags);
    return (u32)sys_recv_impl(fd, (void *)buf_ptr, len, flags);
}

/* V6.69: Linux socketcall多路复用系统调用
 * int socketcall(int call, unsigned long *args)
 * call: 子调用号 (SYS_SOCKET=1, SYS_BIND=2, SYS_CONNECT=3, SYS_LISTEN=4,
 *               SYS_ACCEPT=5, SYS_SEND=9, SYS_RECV=10)
 * args: 指向参数数组的用户空间指针 */
u32 sys_socketcall(u32 call, u32 args_ptr, u32 arg3, u32 arg4)
{
    (void)arg3; (void)arg4;
    if (!args_ptr) return (u32)-1;

    /* V7.78安全修复: 用户指针校验（漏洞C家族） */
    extern int user_ptr_valid(const void *ptr, uint32_t size);
    if (!user_ptr_valid((const void *)args_ptr, 6 * sizeof(u32))) {
        vga_printf("[NET] sys_socketcall: invalid args ptr 0x%x\n", args_ptr);
        return (u32)-1;
    }

    /* 从用户空间读取参数数组（最多6个参数） */
    u32 args[6];
    for (int i = 0; i < 6; i++) {
        args[i] = ((u32 *)args_ptr)[i];
    }

    extern int sys_socket_impl(int domain, int type, int protocol);
    extern int sys_bind_impl(int fd, sockaddr_in_t *addr);
    extern int sys_listen_impl(int fd, int backlog);
    extern int sys_accept_impl(int fd, sockaddr_in_t *addr);
    extern int sys_connect_impl(int fd, sockaddr_in_t *addr);
    extern int sys_send_impl(int fd, const void *buf, u32 len, int flags);
    extern int sys_recv_impl(int fd, void *buf, u32 len, int flags);

    switch (call) {
    case 1:  /* SYS_SOCKET */
        return (u32)sys_socket_impl((int)args[0], (int)args[1], (int)args[2]);
    case 2:  /* SYS_BIND */
        return (u32)sys_bind_impl((int)args[0], (sockaddr_in_t *)args[1]);
    case 3:  /* SYS_CONNECT */
        return (u32)sys_connect_impl((int)args[0], (sockaddr_in_t *)args[1]);
    case 4:  /* SYS_LISTEN */
        return (u32)sys_listen_impl((int)args[0], (int)args[1]);
    case 5:  /* SYS_ACCEPT */
        return (u32)sys_accept_impl((int)args[0], (sockaddr_in_t *)args[1]);
    case 9:  /* SYS_SEND */
        return (u32)sys_send_impl((int)args[0], (const void *)args[1],
                                  (u32)args[2], (int)args[3]);
    case 10: /* SYS_RECV */
        return (u32)sys_recv_impl((int)args[0], (void *)args[1],
                                  (u32)args[2], (int)args[3]);
    default:
        vga_printf("[SOCKETCALL] unknown call %d\n", call);
        return (u32)-1;
    }
}


/* OPEN-05: 32 位 logd32 -> 远程 syslog UDP 的极简发送入口。
 * a1=buf, a2=len, a3=dest_ip (host order), a4=dest_port。
 * 固定源端口 5514，短命 socket，成功返回 0，失败 -1。
 * 这是“发送一条 UDP 报文”的原语，不做 syslog 重试/队列。 */
u32 sys_syslog_send(u32 buf_ptr, u32 len, u32 dest_ip, u32 dest_port)
{
    if (!buf_ptr || len == 0 || len > 1024) return (u32)-1;
    if (dest_ip == 0 || dest_port == 0 || dest_port > 65535) return (u32)-1;
    extern int user_ptr_valid(const void *ptr, uint32_t size);
    if (!user_ptr_valid((const void *)buf_ptr, len)) {
        vga_printf("[SYSLOG] invalid user ptr 0x%x len %d\n", buf_ptr, len);
        return (u32)-1;
    }
    extern int udp_socket(uint16_t local_port);
    extern int udp_sendto(int sockfd, uint32_t dest_ip, uint16_t dest_port,
                          const uint8_t *data, uint32_t data_len);
    extern int udp_close(int sockfd);
    int sock = udp_socket(5514);
    if (sock < 0) sock = udp_socket(0);
    if (sock < 0) return (u32)-1;
    int ret = udp_sendto(sock, dest_ip, (uint16_t)dest_port,
                         (const uint8_t *)buf_ptr, len);
    udp_close(sock);
    return ret > 0 ? 0 : (u32)-1;
}

/* OPEN-05: 32 位 logd32 -> 远程 syslog TCP 的极简发送入口。
 * 参数同 240：a1=buf, a2=len, a3=dest_ip (host order), a4=dest_port。
 * 线上使用 RFC6587 octet-counting：`<十进制长度> <RFC5424 报文>`。
 * 每条报文一条短连接，发送后 FIN 并立即释放 fd，不做连接复用。 */
u32 sys_syslog_tcp_send(u32 buf_ptr, u32 len, u32 dest_ip, u32 dest_port)
{
    if (!buf_ptr || len == 0 || len > 1024) return (u32)-1;
    if (dest_ip == 0 || dest_port == 0 || dest_port > 65535) return (u32)-1;
    extern int user_ptr_valid(const void *ptr, uint32_t size);
    if (!user_ptr_valid((const void *)buf_ptr, len)) {
        vga_printf("[SYSLOG-TCP] invalid user ptr 0x%x len %d\n", buf_ptr, len);
        return (u32)-1;
    }

    /* 帧头最多 4 位十进制 + 1 个空格，报文上限 1024。 */
    char frame[1030];
    int p = 0;
    char digits[12];
    int dn = 0;
    u32 v = len;
    do {
        digits[dn++] = (char)('0' + (v % 10u));
        v /= 10u;
    } while (v && dn < (int)sizeof(digits));
    while (dn > 0) frame[p++] = digits[--dn];
    frame[p++] = ' ';
    memcpy(frame + p, (const void *)buf_ptr, len);
    p += (int)len;

    extern int tcp_connect(uint32_t remote_ip, uint16_t remote_port, uint16_t local_port);
    extern int tcp_send(int fd, const uint8_t *data, uint32_t length);
    extern int tcp_release(int fd);
    /* 短连接立即释放 fd，但同四元组的迟到 FIN-ACK 可能命中下一条连接；
     * 源端口在 5514..5545 轮转，避免上一条的尾包污染下一条。 */
    static uint32_t src_seq = 0;
    uint16_t src_port = (uint16_t)(5514u + (src_seq++ % 32u));
    int fd = tcp_connect(dest_ip, (uint16_t)dest_port, src_port);
    if (fd < 0) return (u32)-1;
    hepu_tcp_state_t state = TCP_STATE_CLOSED;
    if (tcp_get_state(fd, &state) != 0 || state != TCP_STATE_ESTABLISHED) {
        tcp_release(fd);
        return (u32)-1;
    }
    int sent = tcp_send(fd, (const uint8_t *)frame, (u32)p);
    tcp_release(fd);
    return sent == p ? 0 : (u32)-1;
}
