#ifndef SHM64_H
#define SHM64_H

#include <stdint.h>

/* K0: 64 位最小共享内存段。
 *
 * 语义:
 *   - shm64_create(size, owner_pid) 分配一段零初始化物理页，返回段 id；
 *   - shm64_attach(id, pid) 把整段物理页映射到 pid 当前地址空间，返回用户 VA；
 *   - 映射 PTE 带软件位 PTE_SHM，进程退出/地址空间销毁时跳过这些页，物理页由段表统一回收；
 *   - 段最后映射者退出或 owner 退出且无映射者时，段页被释放。
 */
void shm64_init(void);
int  shm64_create(uint64_t size, int owner_pid);
int64_t shm64_attach(int id, int pid);
int  shm64_detach(int id, int pid);
void shm64_release_pid(int pid);

#endif /* SHM64_H */