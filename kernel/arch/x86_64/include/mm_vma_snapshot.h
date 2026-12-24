#ifndef HEPU_MM_VMA_SNAPSHOT_H
#define HEPU_MM_VMA_SNAPSHOT_H

#include <stdint.h>

/* C6: 只读快照，供 /proc/self/maps 与 /proc/self/status 使用。
 * 每项只保留 procfs 需要的字段；路径在锁内复制，调用方不需要持锁。 */
#define MM_VMA_SNAP_NAME_MAX 128
typedef struct {
    uint64_t start;
    uint64_t end;
    uint64_t file_page_off;
    uint32_t prot;
    uint8_t  kind;
    uint8_t  pad[3];
    uint16_t file_id;
    uint16_t pad2;
    char     name[MM_VMA_SNAP_NAME_MAX];
} mm_vma_snap_t;

/* 取当前进程槽的 VMA 快照，返回写入条目数；若 max 不足则只取前 max 项
 * （按起点升序，最多 max 项）。*total 返回当前槽 VMA 总数。 */
int mm64_vma_snapshot_current(mm_vma_snap_t *out, int max, int *total);

#endif
