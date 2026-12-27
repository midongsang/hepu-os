/* 赫普OS S3d-1/P1-4：64 位 ring3 Tasks 任务快照、系统采样与受控结束任务 ABI
 * （唯一事实源）。
 * 只暴露展示字段；结束任务仅允许 /bin/tasks_gui.elf 调用，且内核拒绝
 * 结束自身与唯一桌面/启动器（/bin/udesk64.elf）。
 *
 * ABI 2（P1-4/P2-1a）：hepu_task_info_t 末尾追加累计用户态 CPU tick（1 tick=1ms）
 * 与内存 KB、所在核；SYS_TASK_SAMPLE 返回系统 CPU busy tick、物理内存、
 * 线程计数与网卡累计收发字节的原始采样，费率/百分比由 ring3 按两次采样的
 * 时间差计算。不返回任何模拟值。 */
#ifndef HEPU_TASK_H
#define HEPU_TASK_H

#include <stdint.h>

#define HEPU_TASK_ABI 2u
/* P2-2: 48 槽覆盖 MAX_USER_PROCS(44)+服务/启动余量；旧值 24 会让
 * desk_shell prune_dead_windows 看不到第 25+ 个窗口的 pid 而误剪。 */
#define HEPU_TASK_MAX 48u
#define HEPU_TASK_SAMPLE_ABI 2u

#define HEPU_TASK_FLAG_PROTECTED 0x1u  /* 系统保护：不可结束（桌面/启动器） */
#define HEPU_TASK_FLAG_RUNNING   0x2u  /* 当前有机会被调度上核 */
#define HEPU_TASK_FLAG_STOPPING  0x4u  /* 已登记结束请求，等待目标核清理 */

typedef struct {
    int32_t  pid;
    int32_t  ppid;
    int32_t  mem_pages;   /* 驻留用户物理页（RSS，走用户页表统计） */
    uint32_t flags;       /* HEPU_TASK_FLAG_* */
    char     name[32];    /* 去掉路径与 .elf 后缀的进程名 */
    uint64_t cpu_ticks;   /* 累计用户态运行 tick（1 tick=1ms，由定时器记账） */
    uint32_t mem_kb;      /* 物理页占用换算 KB（mem_pages * 4） */
    int32_t  core;        /* 当前进入用户态的核，-1=未运行 */
} hepu_task_info_t;

/* SYS_TASK_SAMPLE 输出：原始累计值，不伪造速率/百分比。 */
typedef struct {
    uint32_t abi;            /* HEPU_TASK_SAMPLE_ABI */
    uint32_t size;           /* sizeof(hepu_task_sample_t) */
    uint32_t ncpu;           /* 在线 CPU 数（至少 1） */
    uint32_t proc_count;     /* 当前活动 ring3 用户进程数 */
    uint64_t uptime_ms;      /* 单调时钟毫秒 */
    uint64_t busy_ticks;     /* 所有活动用户进程累计用户态 tick 之和 */
    uint64_t mem_total_bytes;
    uint64_t mem_used_bytes; /* 非空闲物理内存口径（total - free） */
    uint64_t mem_free_bytes;
    uint64_t net_rx_bytes;   /* 0 号网络设备累计接收字节，无设备=0 */
    uint64_t net_tx_bytes;   /* 0 号网络设备累计发送字节，无设备=0 */
    uint32_t threads_total;  /* uthread_get_stats total（累计创建数，同 hpdesk THREADS） */
    uint32_t threads_active; /* 当前存活用户线程数 */
} hepu_task_sample_t;

/* 结束用户进程的返回：0=已提交结束请求/已释放；-1=目标不存在或失败；
 * -2=拒绝结束自己；-3=目标受保护（桌面/启动器）。 */
#define HEPU_TASK_KILL_SELF      (-2)
#define HEPU_TASK_KILL_PROTECTED (-3)

#endif /* HEPU_TASK_H */
