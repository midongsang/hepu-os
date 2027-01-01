/* ============================================================================
 * 赫普OS - ext2文件系统共享算法
 * 架构无关，32位和64位共用
 * V0.10.120: 统一源码树P0-2，从ext2_64.c提取核心算法
 * ========================================================================== */

#ifndef EXT2_ALGO_H
#define EXT2_ALGO_H

#include <stdint.h>
#include "ext2_shared.h"

/* 块读写回调（架构相关） */
typedef int (*ext2_read_block_fn)(uint32_t block, uint8_t *buffer);
typedef int (*ext2_write_block_fn)(uint32_t block, const uint8_t *buffer);
/* 可选批量读回调：从物理块 block 起连续读 count 个块到 buffer。NULL 时
 * 逐块走 read_block（32 位/宿主测试不受影响）。 */
typedef int (*ext2_read_blocks_fn)(uint32_t block, uint32_t count, uint8_t *buffer);

/* ext2上下文（包含超级块和回调） */
typedef struct {
    ext2_superblock_t sb;
    uint32_t block_size;
    uint32_t group_count;
    ext2_read_block_fn read_block;
    ext2_read_blocks_fn read_blocks;  /* 可选，NULL=逐块回退 */
    ext2_write_block_fn write_block;
    uint8_t *block_buf;  /* 临时块缓冲区（至少block_size字节） */
    /* 分配策略回调（可选）。设置后共享算法不再直接改位图/GDT，而是把
     * 分配/释放交给调用方，避免 32 位 RAM GDT 与共享上下文两套账。 */
    uint32_t (*alloc_block)(void *ctx);
    void (*free_block)(void *ctx, uint32_t block);
    void *policy_ctx;
    /* 块分配批处理缓存（M5-00 性能）：一次 write 内位图/GDT/超级块只在
     * begin/end 边界刷新，避免每 1KB 块写 6+ 次元数据；alloc_hint 让扫描
     * 从上次位置继续，不再每次从第 0 位重扫。 */
    int alloc_batch;
    int alloc_cache_valid;
    int alloc_cache_dirty;
    uint32_t alloc_hint_group;
    uint32_t alloc_hint_bit;
    uint32_t alloc_cache_group;
    uint32_t alloc_cache_gd_block;
    uint32_t alloc_cache_gd_off;
    uint32_t alloc_cache_bbm;
    uint32_t alloc_cache_ibm;
    uint32_t alloc_cache_it;
    uint32_t alloc_cache_it_blocks;
    uint32_t alloc_cache_free;
    uint8_t alloc_cache_bitmap[4096];
} ext2_context_t;

/* 核心算法函数 */
int ext2_algo_init(ext2_context_t *ctx, ext2_read_block_fn read_fn, ext2_write_block_fn write_fn, uint8_t *buf);

/* 安全修复：校验磁盘提供的超级块参数（块大小、每组块/inode数、inode大小等）。
 * 挂载路径必须在使用这些字段做除法/移位/缓冲区索引之前调用。
 * 返回 0=合法，<0=非法 */
int ext2_algo_validate_sb(const ext2_superblock_t *sb);
int ext2_algo_read_inode(ext2_context_t *ctx, uint32_t ino, ext2_inode_t *inode);
int ext2_algo_write_inode(ext2_context_t *ctx, uint32_t ino, const ext2_inode_t *inode);
int ext2_algo_read_data_block(ext2_context_t *ctx, const ext2_inode_t *inode, uint32_t block_idx, uint8_t *buffer);
int ext2_algo_write_data_block(ext2_context_t *ctx, ext2_inode_t *inode, uint32_t block_idx, const uint8_t *buffer);
int ext2_algo_find_in_dir(ext2_context_t *ctx, const ext2_inode_t *dir_inode, const char *name, uint32_t *found_ino);
int ext2_algo_lookup(ext2_context_t *ctx, const char *path, uint32_t *ino);
uint32_t ext2_algo_alloc_block(ext2_context_t *ctx);
int ext2_algo_alloc_begin(ext2_context_t *ctx);
int ext2_algo_alloc_end(ext2_context_t *ctx);
int ext2_algo_free_block(ext2_context_t *ctx, uint32_t block_num);
uint32_t ext2_algo_alloc_inode(ext2_context_t *ctx);
int ext2_algo_free_inode(ext2_context_t *ctx, uint32_t ino);
void ext2_algo_free_data_blocks(ext2_context_t *ctx, ext2_inode_t *inode);
void ext2_algo_sync_sb(ext2_context_t *ctx);
int ext2_algo_add_dir_entry(ext2_context_t *ctx, uint32_t dir_ino, const char *name, uint32_t ino, uint8_t file_type);
int ext2_algo_read_file(ext2_context_t *ctx, const char *path, uint8_t *buffer, uint32_t max_size);
int ext2_algo_read_file_offset(ext2_context_t *ctx, const char *path, uint8_t *buffer, uint32_t max_size, uint32_t offset);

#endif /* EXT2_ALGO_H */
