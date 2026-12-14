/* M1 32 位 Linux ABI 探针：动态 glibc hello（i386）
 * 只验证 64 位主线能否加载 ELF32、走 int 0x80、跑通 ld-linux.so.2。 */
#include <stdio.h>
int main(void) {
    printf("[M1:hello32] Hello, 32-bit Linux! sizeof(long)=%zu\n", sizeof(long));
    return 0;
}
