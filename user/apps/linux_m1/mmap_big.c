/* M2-06 附带：验证 mmap arena 扩容（OPEN-M2-06-01）。
 *
 * 背景：低区 arena 只有 56MB（0x64000000-0x67800000），装不下 libLLVM-11
 * 这类 75MB 的 DSO；内核已加高位补充 arena（0x70000000-0x7FFF0000）。
 * 这个探针按 96MB / 64MB / 32MB 顺序要，前面超出低区、后面只能从高区出，
 * 每块都写满并回读校验，最后打印每块基址 —— 地址落在哪个区一眼能看出来。
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

static int grab(size_t mb)
{
    size_t len = mb << 20;
    unsigned char *p = mmap(0, len, PROT_READ | PROT_WRITE,
                            MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (p == MAP_FAILED) {
        fprintf(stderr, "[big] %zu MB: mmap FAILED\n", mb);
        return -1;
    }
    /* 每 4KB 写一个标记，全部写一遍（页必须真分配、真可写） */
    for (size_t off = 0; off < len; off += 4096)
        p[off] = (unsigned char)(off / 4096);
    size_t bad = 0;
    for (size_t off = 0; off < len; off += 4096)
        if (p[off] != (unsigned char)(off / 4096)) bad++;
    fprintf(stderr, "[big] %zu MB ok at %p (bad=%zu)\n", mb, (void *)p, bad);
    munmap(p, len);
    return 0;
}

int main(void)
{
    fprintf(stderr, "[big] start\n");
    if (grab(96) != 0) return 2;
    if (grab(64) != 0) return 3;
    if (grab(32) != 0) return 4;
    fprintf(stderr, "[big] done\n");
    return 0;
}
