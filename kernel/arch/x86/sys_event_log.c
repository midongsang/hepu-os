/* ============================================================================
 * 赫普OS 32 位 - OPEN-05 事件环用户态接口
 *
 * 32 位 int 0x80 ABI 只有 4 个参数，不能复用 64 位的六参数封装。这里收窄为：
 *   cmd=0: a2=after_seq, a3=event_log_entry_t* 用户缓冲, a4=max(<=32)
 *          返回本批条数；调用方从最后一条的 seq 推进游标。
 *   cmd=1: a2=uint32_t[6] 用户缓冲，回写 [year, month, day, hour, minute, second]。
 *   cmd=2: a2=uint32_t[2] 用户缓冲，回写 [oldest_seq, newest_seq]（空环为 0）。
 *
 * 条目按 32 位原生 event_log_entry_t 布局直接拷贝；32 位 logd 必须使用同一
 * 结构定义，不能拿 64 位 ABI 的 192 字节镜像。
 * ========================================================================== */
#include <stdint.h>
#include <stddef.h>
#include "event_log.h"
#include "rtc.h"

#define EVENT_LOG_PULL32_MAX 32

extern uint32_t copy_to_user(void *dst, const void *src, uint32_t n);

uint32_t sys_event_log_pull(uint32_t cmd, uint32_t a2, uint32_t a3, uint32_t a4)
{
    if (cmd == 1) {
        int h = 0, m = 0, s = 0, d = 0, mo = 0, y = 0;
        uint32_t tm[6];
        if (a2 == 0) return (uint32_t)-1;
        if (rtc_get_time(&h, &m, &s, &d, &mo, &y) != 0) return (uint32_t)-1;
        if (y < 1970 || mo < 1 || mo > 12 || d < 1 || d > 31) return (uint32_t)-1;
        tm[0] = (uint32_t)y;
        tm[1] = (uint32_t)mo;
        tm[2] = (uint32_t)d;
        tm[3] = (uint32_t)h;
        tm[4] = (uint32_t)m;
        tm[5] = (uint32_t)s;
        return copy_to_user((void *)(uintptr_t)a2, tm, sizeof(tm)) == 0
               ? 0u : (uint32_t)-1;
    }

    if (cmd == 2) {
        uint32_t st[2];
        if (a2 == 0) return (uint32_t)-1;
        st[0] = event_log_oldest_seq();
        st[1] = event_log_newest_seq();
        return copy_to_user((void *)(uintptr_t)a2, st, sizeof(st)) == 0
               ? 0u : (uint32_t)-1;
    }

    if (cmd != 0) return (uint32_t)-1;
    if (a3 == 0 || a4 == 0 || a4 > EVENT_LOG_PULL32_MAX) return (uint32_t)-1;

    static event_log_entry_t recs[EVENT_LOG_PULL32_MAX];
    uint32_t last = 0, oldest = 0;
    uint32_t n = event_log_pull_after((uint32_t)a2, recs, a4, &last, &oldest);
    if (n > 0 &&
        copy_to_user((void *)(uintptr_t)a3, recs,
                     (uint32_t)(n * sizeof(event_log_entry_t))) != 0) {
        return (uint32_t)-1;
    }
    return n;
}
