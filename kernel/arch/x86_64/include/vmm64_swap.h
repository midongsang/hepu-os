#ifndef HEPU_VMM64_SWAP_H
#define HEPU_VMM64_SWAP_H

#include <stdint.h>

/* P1-4: 用户页换出扫描的统计结果；vmm64.c 与 memory_pressure.c 共用。 */
typedef struct {
    uint32_t swapped;      /* 成功换出页数 */
    uint32_t failed;       /* 符合条件但换出失败的页数 */
    uint32_t slot_full;    /* 1=因 swap 槽满停止 */
    uint32_t skipped;      /* 未映射/内核页/COW/锁定页等跳过页数 */
    uint64_t next;         /* 下一轮扫描起点；到 end 则等于 end */
} vmm64_swap_stats_t;

#endif
