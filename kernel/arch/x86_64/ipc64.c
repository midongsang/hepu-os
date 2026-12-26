/* M67 OPEN-06: 64 位用户态邮箱实现。
 *
 * 队列必须由 owner 先 create；send 不自动建队列，避免向已崩溃/旧 PID
 * 发送时悄悄造出一个没人读的邮箱。recv 只允许 owner（syscall 入口只用
 * 当前 user PID 查询，用户态无法指定别人的队列）。所有结构变更由一把
 * 全局自旋锁保护，消息复制在锁内完成，保证并发客户端不丢消息。
 */
#include <stdint.h>
#include <stddef.h>
#include "ipc64.h"
#include "spinlock.h"

/* V0.69.3 S2e: 桌面窗口上限 16, 每窗应用一个邮箱 + 桌面/常驻服务留余量 */
#define IPC64_MAX_QUEUES 24
#define IPC64_MAX_MESSAGES 32

typedef struct {
    int used;
    uint32_t owner_pid;
    int head;
    int count;
    ipc64_message_t messages[IPC64_MAX_MESSAGES];
} ipc64_queue_t;

static ipc64_queue_t g_queues[IPC64_MAX_QUEUES];
static spinlock_t g_ipc64_lock;

void ipc64_init(void)
{
    for (int i = 0; i < IPC64_MAX_QUEUES; i++) {
        g_queues[i].used = 0;
        g_queues[i].owner_pid = 0;
        g_queues[i].head = 0;
        g_queues[i].count = 0;
    }
    spinlock_init(&g_ipc64_lock);
}

static ipc64_queue_t *find_queue_locked(uint32_t pid)
{
    for (int i = 0; i < IPC64_MAX_QUEUES; i++) {
        if (g_queues[i].used && g_queues[i].owner_pid == pid)
            return &g_queues[i];
    }
    return NULL;
}

static ipc64_queue_t *alloc_queue_locked(uint32_t pid)
{
    for (int i = 0; i < IPC64_MAX_QUEUES; i++) {
        if (!g_queues[i].used) {
            g_queues[i].used = 1;
            g_queues[i].owner_pid = pid;
            g_queues[i].head = 0;
            g_queues[i].count = 0;
            return &g_queues[i];
        }
    }
    return NULL;
}

int ipc64_queue_create(uint32_t pid)
{
    if (pid == 0) return -1;
    uint64_t flags = spinlock_lock_irqsave(&g_ipc64_lock);
    ipc64_queue_t *q = find_queue_locked(pid);
    if (!q) q = alloc_queue_locked(pid);
    spinlock_unlock_irqrestore(&g_ipc64_lock, flags);
    return q ? 0 : -1;
}

int ipc64_queue_destroy(uint32_t pid)
{
    if (pid == 0) return -1;
    uint64_t flags = spinlock_lock_irqsave(&g_ipc64_lock);
    ipc64_queue_t *q = find_queue_locked(pid);
    if (q) {
        q->used = 0;
        q->owner_pid = 0;
        q->head = 0;
        q->count = 0;
    }
    spinlock_unlock_irqrestore(&g_ipc64_lock, flags);
    return q ? 0 : -1;
}

int ipc64_send(uint32_t caller_pid, uint32_t target_pid, uint32_t type,
               const void *data, uint32_t length)
{
    if (caller_pid == 0 || target_pid == 0) return -1;
    if (length > IPC64_DATA_MAX) return -1;

    uint64_t flags = spinlock_lock_irqsave(&g_ipc64_lock);
    ipc64_queue_t *q = find_queue_locked(target_pid);
    if (!q) {
        spinlock_unlock_irqrestore(&g_ipc64_lock, flags);
        return -1;
    }
    if (q->count >= IPC64_MAX_MESSAGES) {
        spinlock_unlock_irqrestore(&g_ipc64_lock, flags);
        return -2;
    } else {
        int idx = (q->head + q->count) % IPC64_MAX_MESSAGES;
        ipc64_message_t *m = &q->messages[idx];
        m->sender_pid = caller_pid;
        m->type = type;
        m->length = length;
        if (length && data)
            for (uint32_t i = 0; i < length; i++) m->data[i] = ((const uint8_t *)data)[i];
        q->count++;
    }
    spinlock_unlock_irqrestore(&g_ipc64_lock, flags);
    return 0;
}

int ipc64_try_recv(uint32_t pid, ipc64_message_t *out)
{
    if (pid == 0 || !out) return -1;
    uint64_t flags = spinlock_lock_irqsave(&g_ipc64_lock);
    ipc64_queue_t *q = find_queue_locked(pid);
    if (!q || q->count == 0) {
        spinlock_unlock_irqrestore(&g_ipc64_lock, flags);
        return 0;   /* 空邮箱不是错误 */
    }
    *out = q->messages[q->head];
    q->head = (q->head + 1) % IPC64_MAX_MESSAGES;
    q->count--;
    spinlock_unlock_irqrestore(&g_ipc64_lock, flags);
    return 1;
}

/* 先 peek 再 copy_to_user，成功后才出队：copy_to_user 失败不能吞消息。
 * 用户态同一邮箱通常单线程消费；多线程并发 recv 仍允许重复投递同一
 * 条消息（语义是 at-least-once），但不会静默丢消息。 */
int ipc64_peek(uint32_t pid, ipc64_message_t *out)
{
    if (pid == 0 || !out) return -1;
    uint64_t flags = spinlock_lock_irqsave(&g_ipc64_lock);
    ipc64_queue_t *q = find_queue_locked(pid);
    if (!q || q->count == 0) {
        spinlock_unlock_irqrestore(&g_ipc64_lock, flags);
        return 0;
    }
    *out = q->messages[q->head];
    spinlock_unlock_irqrestore(&g_ipc64_lock, flags);
    return 1;
}

int ipc64_drop(uint32_t pid)
{
    if (pid == 0) return -1;
    uint64_t flags = spinlock_lock_irqsave(&g_ipc64_lock);
    ipc64_queue_t *q = find_queue_locked(pid);
    if (!q || q->count == 0) {
        spinlock_unlock_irqrestore(&g_ipc64_lock, flags);
        return 0;
    }
    q->head = (q->head + 1) % IPC64_MAX_MESSAGES;
    q->count--;
    spinlock_unlock_irqrestore(&g_ipc64_lock, flags);
    return 1;
}

int ipc64_pending(uint32_t pid)
{
    if (pid == 0) return 0;
    uint64_t flags = spinlock_lock_irqsave(&g_ipc64_lock);
    ipc64_queue_t *q = find_queue_locked(pid);
    int n = q ? q->count : 0;
    spinlock_unlock_irqrestore(&g_ipc64_lock, flags);
    return n;
}
