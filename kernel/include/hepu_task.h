/* 赫普OS S3d-1：64 位 ring3 Tasks 任务快照与受控结束任务 ABI（唯一事实源）。
 * 只暴露展示字段；结束任务仅允许 /bin/tasks_gui.elf 调用，且内核拒绝
 * 结束自身与唯一桌面/启动器（/bin/udesk64.elf）。 */
#ifndef HEPU_TASK_H
#define HEPU_TASK_H

#include <stdint.h>

#define HEPU_TASK_ABI 1u
#define HEPU_TASK_MAX 24u

#define HEPU_TASK_FLAG_PROTECTED 0x1u  /* 系统保护：不可结束（桌面/启动器） */
#define HEPU_TASK_FLAG_RUNNING   0x2u  /* 当前有机会被调度上核 */
#define HEPU_TASK_FLAG_STOPPING  0x4u  /* 已登记结束请求，等待目标核清理 */

typedef struct {
    int32_t  pid;
    int32_t  ppid;
    int32_t  mem_pages;   /* 已计入物理页 */
    uint32_t flags;       /* HEPU_TASK_FLAG_* */
    char     name[32];    /* 去掉路径与 .elf 后缀的进程名 */
} hepu_task_info_t;

/* 结束用户进程的返回：0=已提交结束请求/已释放；-1=目标不存在或失败；
 * -2=拒绝结束自己；-3=目标受保护（桌面/启动器）。 */
#define HEPU_TASK_KILL_SELF      (-2)
#define HEPU_TASK_KILL_PROTECTED (-3)

#endif /* HEPU_TASK_H */
