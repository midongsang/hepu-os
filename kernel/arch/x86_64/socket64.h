#ifndef SOCKET64_H
#define SOCKET64_H

#include <stdint.h>

/* 64 位 BSD socket 内核实现；返回值遵循内核内部约定：0/正数为成功，负数为 errno。 */
int socket64_init(void);
int socket64_socket(int domain, int type, int protocol);
int socket64_bind(int fd, const void *addr, int addrlen);
int socket64_listen(int fd, int backlog);
int socket64_accept(int fd, void *addr, int *addrlen);
int socket64_accept4(int fd, void *addr, int *addrlen, int flags);
int socket64_get_cloexec(int fd);
int socket64_set_cloexec(int fd, int v);
int socket64_connect(int fd, const void *addr, int addrlen);
int socket64_send(int fd, const void *buf, int len, int flags);
int socket64_send_kbuf(int fd, const void *buf, int len);
int socket64_send_kbuf_flags(int fd, const void *buf, int len, int flags);
int socket64_recv(int fd, void *buf, int len, int flags);
int socket64_sendto(int fd, const void *buf, int len, int flags,
                    const void *dest, int destlen);
int socket64_recvfrom(int fd, void *buf, int len, int flags,
                      void *src, int *srclen);
int socket64_getsockname(int fd, void *addr, int *addrlen);
int socket64_getpeername(int fd, void *addr, int *addrlen);
int socket64_socketpair(int domain, int type, int protocol, int *fds);
int socket64_shutdown(int fd, int how);
int socket64_setsockopt(int fd, int level, int optname, const void *optval, int optlen);
int socket64_getsockopt(int fd, int level, int optname, void *optval, int *optlen);
int socket64_close(int fd);
int socket64_is_socket(int fd);
int socket64_get_count(void);
int socket64_poll_events(int fd);

#endif /* SOCKET64_H */
