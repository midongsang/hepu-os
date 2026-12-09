/* M67 OPEN-06: 64 位用户态邮箱 ABI。
 *
 * 这不是把 legacy 32 位 ipc.c 搬过来：64 位内核不链接那个模块。这里只做
 * 「按 PID 的异步邮箱」最小语义：create 绑定 owner，send 记录 sender，
 * recv 只能由 owner 取。ABI 为 3 个 uint32 + 256 字节 data，共 268 字节。
 */
#ifndef IPC64_H
#define IPC64_H

#include <stdint.h>

#define IPC64_DATA_MAX 256

typedef struct {
    uint32_t sender_pid;
    uint32_t type;
    uint32_t length;
    uint8_t  data[IPC64_DATA_MAX];
} ipc64_message_t;

void ipc64_init(void);
int  ipc64_queue_create(uint32_t pid);
int  ipc64_queue_destroy(uint32_t pid);
int  ipc64_send(uint32_t caller_pid, uint32_t target_pid, uint32_t type,
                const void *data, uint32_t length);
int  ipc64_try_recv(uint32_t pid, ipc64_message_t *out);
int  ipc64_peek(uint32_t pid, ipc64_message_t *out);
int  ipc64_drop(uint32_t pid);
int  ipc64_pending(uint32_t pid);

#endif
