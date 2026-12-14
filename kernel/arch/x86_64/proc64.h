#ifndef PROC64_H
#define PROC64_H

/* 最小只读 procfs：路径 → id（0 表示不是受支持的 /proc 文件） */
int proc64_id(const char *path);

/* 按 fd offset 读取伪文件内容到用户缓冲（用户指针由本函数做 copy_to_user）。
 * 返回读取字节数，0 表示已到末尾，负数为 errno。 */
int proc64_read(const char *path, int offset, char *ubuf, int count);

#endif /* PROC64_H */
