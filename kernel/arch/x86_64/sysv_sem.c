/* ============================================================================
 * 赫普OS - i386 SysV 信号量（semget / semctl / semop / semtimedop）
 *
 * 背景：steamcmd 的 steamclient.so 用 SysV 信号量做线程工作提交/完成同步。
 * int80 的 ipc(117) 曾经是空桩（semop 的 SEMTIMEDOP 子调用更直接落到
 * -ENOSYS），导致等待信号量的工作线程立刻继续执行、在 std::function
 * 尚未赋值时抛 bad_function_call -> abort（M5-00 run100 已取证）。
 *
 * 本文件实现最小的真实语义：
 *   - semget：按 key 查/建，返回稳定非负 semid（1 起）
 *   - semctl：SETVAL(16) 写初值、IPC_RMID(0) 删除、GETVAL/GETPID 查询；
 *             glibc i386 会在 cmd 上或 0x100(IPC_64)，这里掩掉低 8 位
 *   - semop/semtimedop：SOP 数组原子检查/提交；IPC_NOWAIT 不可满足返回
 *             -EAGAIN，Steam 的 CSemaphore 走 IPC_NOWAIT + usleep 轮询
 *
 * 已知限制：
 *   - 阻塞 semop 通过 uthread 挂起 + 把保存的返回地址回退到 int 0x80
 *     重入实现；带 timeout 的 semtimedop 暂按无限等待处理
 *   - SEM_UNDO 接受但不记录/不回滚
 *   - GETALL / SETALL / IPC_STAT 暂返回 -EINVAL
 * ========================================================================== */
#include <stdint.h>

/* 64 位内核里 irq.h 的 pushfl/popl 汇编不合法，这里用 pushfq/popfq 做
 * 本文件私有临界区（短临界区：关中断 + 原子自旋，避免同核重入）。 */
static inline uint64_t sem_irq_save(void)
{
    uint64_t f;
    __asm__ volatile("pushfq; popq %0" : "=r"(f) :: "memory");
    return f;
}
static inline void sem_irq_disable(void) { __asm__ volatile("cli" ::: "memory"); }
static inline void sem_irq_restore(uint64_t f)
{
    __asm__ volatile("pushq %0; popfq" :: "r"(f) : "memory");
}

extern int copy_from_user(void *dst, const void *src, unsigned long n);
extern int copy_to_user(void *dst, const void *src, unsigned long n);

#define SYSV_SEM_MAX_SETS   256
#define SYSV_SEM_MAX_NSEMS  16
#define SYSV_SEM_MAX_OPS    64

#define IPC_CREAT   01000
#define IPC_EXCL    02000
#define IPC_NOWAIT  04000
#define SEMVMX      32767

#define IPC_RMID    0
#define IPC_SET     1
#define IPC_STAT    2
#define GETPID      11
#define GETVAL      12
#define GETALL      13
#define GETNCNT     14
#define GETZCNT     15
#define SETVAL      16
#define SETALL      17

typedef struct {
    uint8_t  used;
    int32_t  key;
    uint16_t nsems;
    int32_t  val[SYSV_SEM_MAX_NSEMS];
    int32_t  sempid[SYSV_SEM_MAX_NSEMS];
} sysv_sem_set_t;

/* i386 struct sembuf：unsigned short sem_num; short sem_op; short sem_flg; */
typedef struct __attribute__((packed)) {
    uint16_t sem_num;
    int16_t  sem_op;
    int16_t  sem_flg;
} sysv_sembuf32_t;

static sysv_sem_set_t g_sem_sets[SYSV_SEM_MAX_SETS];
static volatile int g_sem_lock;


static uint64_t sem_lock(void)
{
    uint64_t flags = sem_irq_save();
    sem_irq_disable();
    while (__atomic_exchange_n(&g_sem_lock, 1, __ATOMIC_ACQUIRE))
        __asm__ volatile("pause" ::: "memory");
    return flags;
}

static void sem_unlock(uint64_t flags)
{
    __atomic_store_n(&g_sem_lock, 0, __ATOMIC_RELEASE);
    sem_irq_restore(flags);
}

/* 阻塞 semop 的等待令牌（高 32 位带标记，避开用户态 futex 地址） */
extern int uthread_sem_prepare_block32(uint64_t *f, uint64_t token);
extern int uthread_sem_switch_blocked32(uint64_t *f, int cur, uint64_t *out_rax);
extern void uthread_sem_wake_waiters(uint64_t token);
#define SYSV_SEM_WAIT_TOKEN(semid) (0x53454D0000000000ULL | (uint32_t)(semid))

static int64_t do_semget(uint32_t key, uint32_t nsems, uint32_t semflg)
{
    if (nsems == 0 || nsems > SYSV_SEM_MAX_NSEMS) return -22; /* EINVAL */

    uint64_t f = sem_lock();
    int found = -1, free_idx = -1;
    for (int i = 0; i < SYSV_SEM_MAX_SETS; i++) {
        if (g_sem_sets[i].used) {
            if (key != 0 && g_sem_sets[i].key == (int32_t)key) {
                found = i;
                break;
            }
        } else if (free_idx < 0) {
            free_idx = i;
        }
    }

    if (found >= 0) {
        if ((semflg & IPC_CREAT) && (semflg & IPC_EXCL)) {
            sem_unlock(f);
            return -17; /* EEXIST */
        }
        if (nsems > g_sem_sets[found].nsems) {
            sem_unlock(f);
            return -22;
        }
        int id = found + 1;
        sem_unlock(f);
        return id;
    }

    if (!(semflg & IPC_CREAT)) {
        sem_unlock(f);
        return -2; /* ENOENT */
    }
    if (free_idx < 0) {
        sem_unlock(f);
        return -28; /* ENOSPC */
    }

    sysv_sem_set_t *s = &g_sem_sets[free_idx];
    for (int k = 0; k < SYSV_SEM_MAX_NSEMS; k++) {
        s->val[k] = 0;
        s->sempid[k] = 0;
    }
    s->used = 1;
    s->key = (int32_t)key;
    s->nsems = (uint16_t)nsems;
    int id = free_idx + 1;
    sem_unlock(f);

    return id;
}

static int64_t do_semctl(int32_t semid, int32_t semnum, uint32_t cmd_raw,
                         uint64_t argp)
{
    /* glibc i386 的 __semctl64 会给命令或上 IPC_64(0x100)；内核只看低 8 位 */
    uint32_t cmd = cmd_raw & 0xff;

    if (semid <= 0 || semid > SYSV_SEM_MAX_SETS) return -22;
    int idx = semid - 1;
    if (idx >= SYSV_SEM_MAX_SETS) return -22;

    if (cmd == IPC_RMID) {
        uint64_t f = sem_lock();
        if (!g_sem_sets[idx].used) {
            sem_unlock(f);
            return -22;
        }
        g_sem_sets[idx].used = 0;
        sem_unlock(f);
        uthread_sem_wake_waiters(SYSV_SEM_WAIT_TOKEN(semid));
        return 0;
    }

    if (cmd == SETVAL) {
        /* glibc 把 union semun 的实参放进用户栈局部槽，再把该槽地址作为
         * ipc 的 ptr 传入；kernel 从 ptr 读出 4 字节值。极少数直接传值的
         * 调用者：copy 失败且参数很小则按字面值处理。 */
        int32_t newval = 0;
        if (copy_from_user(&newval, (const void *)(uintptr_t)argp, 4) != 0) {
            if (argp <= 0xffffu) {
                newval = (int32_t)argp;
            } else {
                return -14; /* EFAULT */
            }
        }
        if (newval < 0 || newval > SEMVMX) return -34; /* ERANGE */

        uint64_t f = sem_lock();
        sysv_sem_set_t *s = &g_sem_sets[idx];
        if (!s->used) {
            sem_unlock(f);
            return -22;
        }
        if (semnum < 0 || semnum >= (int32_t)s->nsems) {
            sem_unlock(f);
            return -22;
        }
        s->val[semnum] = newval;
        sem_unlock(f);
        if (newval > 0)
            uthread_sem_wake_waiters(SYSV_SEM_WAIT_TOKEN(semid));

        return 0;
    }

    uint64_t f = sem_lock();
    sysv_sem_set_t *s = &g_sem_sets[idx];
    if (!s->used) {
        sem_unlock(f);
        return -22;
    }

    switch (cmd) {
    case IPC_SET:
        sem_unlock(f);
        return 0;
    case IPC_STAT:
    case GETALL:
    case SETALL:
        sem_unlock(f);
        return -22;
    case GETPID:
    case GETVAL:
    case GETNCNT:
    case GETZCNT:
        if (semnum < 0 || semnum >= (int32_t)s->nsems) {
            sem_unlock(f);
            return -22;
        }
        {
            int32_t rv = 0;
            if (cmd == GETVAL) rv = s->val[semnum];
            else if (cmd == GETPID) rv = s->sempid[semnum];
            sem_unlock(f);
            return rv;
        }
    default:
        sem_unlock(f);
        return -22;
    }
}

static int64_t do_semop(int32_t semid, uint32_t nsops, uint64_t sops_ptr,
                        uint64_t *frame, uint64_t *out_rax, int *switched)
{
    if (semid <= 0 || semid > SYSV_SEM_MAX_SETS) return -22;
    if (nsops == 0 || nsops > SYSV_SEM_MAX_OPS) return -22;

    sysv_sembuf32_t ops[SYSV_SEM_MAX_OPS];
    if (copy_from_user(ops, (const void *)(uintptr_t)sops_ptr,
                       nsops * sizeof(sysv_sembuf32_t)) != 0)
        return -14;

    int idx = semid - 1;
    for (;;) {
        uint64_t f = sem_lock();
        sysv_sem_set_t *s = &g_sem_sets[idx];
        if (!s->used) {
            sem_unlock(f);
            return -22;
        }

        int32_t temp[SYSV_SEM_MAX_NSEMS];
        for (int k = 0; k < s->nsems; k++) temp[k] = s->val[k];

        int blocked = 0, nowait = 0, inc = 0;
        for (uint32_t i = 0; i < nsops; i++) {
            uint32_t num = ops[i].sem_num;
            int32_t op = ops[i].sem_op;
            uint16_t flg = (uint16_t)ops[i].sem_flg;
            if (num >= s->nsems) {
                sem_unlock(f);
                return -22;
            }
            if (flg & IPC_NOWAIT) nowait = 1;
            if (op > 0) {
                if (temp[num] + op > SEMVMX) {
                    sem_unlock(f);
                    return -34;
                }
                temp[num] += op;
                inc = 1;
            } else if (op == 0) {
                if (temp[num] != 0) {
                    blocked = 1;
                    break;
                }
            } else {
                int32_t need = -op;
                if (temp[num] < need) {
                    blocked = 1;
                    break;
                }
                temp[num] -= need;
            }
        }

        if (blocked) {
            if (nowait || !frame) {
                sem_unlock(f);
                return -11; /* EAGAIN */
            }
            uint64_t token = SYSV_SEM_WAIT_TOKEN(semid);
            /* 持锁登记阻塞，避免 post 在“判定阻塞→切线程”之间丢失唤醒 */
            int cur = uthread_sem_prepare_block32(frame, token);
            if (cur < 0) {
                sem_unlock(f);
                return -11;
            }
            sem_unlock(f);
            uint64_t out = 0;
            int wr = uthread_sem_switch_blocked32(frame, cur, &out);
            if (wr == 1) {
                if (out_rax) *out_rax = out;
                if (switched) *switched = 1;
                return 0;
            }
            if (wr == 2)
                continue;   /* 原地醒来，重试整组 sembuf */
            return -11;
        }

        for (int k = 0; k < s->nsems; k++) s->val[k] = temp[k];
        for (uint32_t i = 0; i < nsops; i++)
            s->sempid[ops[i].sem_num] = 0;
        sem_unlock(f);

        if (inc)
            uthread_sem_wake_waiters(SYSV_SEM_WAIT_TOKEN(semid));
        return 0;
    }
}

/* int80 ipc(117) 入口：a1=call, a2=first, a3=second, a4=third, a5=ptr, a6=fifth.
 * frame/out_rax/switched 用于阻塞 semop 的 32 位线程挂起与重入重启。 */
int64_t sysv_sem_ipc(uint32_t call, uint32_t first, uint32_t second,
                     uint32_t third, uint64_t ptr, uint64_t fifth,
                     uint64_t *frame, uint64_t *out_rax, int *switched)
{
    (void)fifth;
    if (switched) *switched = 0;
    /* i386 SysV 共享内存与信号量共用 ipc(117)：
     * SHMAT=21 / SHMDT=22 / SHMGET=23 / SHMCTL=24（见 sysv_shm.c）。 */
    if (call >= 21 && call <= 24) {
        extern int64_t sysv_shm_ipc_32(uint32_t call, uint32_t first, uint32_t second,
                                       uint32_t third, uint64_t ptr, uint64_t fifth,
                                       uint64_t *out_rax);
        return sysv_shm_ipc_32(call, first, second, third, ptr, fifth, out_rax);
    }
    switch (call) {
    case 2: /* SEMGET(key, nsems, semflg) */
        return do_semget(first, second, third);
    case 3: /* SEMCTL(semid, semnum, cmd, arg) */
        return do_semctl((int32_t)first, (int32_t)second, third, ptr);
    case 1: /* SEMOP(semid, ptr=sops, nsops=second) */
    case 4: /* SEMTIMEDOP(semid, ptr=sops, nsops=second, timeout=fifth) */
        return do_semop((int32_t)first, second, ptr, frame, out_rax, switched);
    default:
        return -38; /* ENOSYS */
    }
}
