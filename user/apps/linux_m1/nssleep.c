#include <stdio.h>
#include <time.h>
int main(void) {
    struct timespec ts, t1, t2;
    ts.tv_sec = 0; ts.tv_nsec = 10 * 1000000;
    printf("[NS] begin\n");
    clock_gettime(1, &t1);
    for (int i = 0; i < 50; i++) {
        int r = nanosleep(&ts, 0);
        if (i % 10 == 0 || i == 49) printf("[NS] i=%d r=%d\n", i, r);
    }
    clock_gettime(1, &t2);
    printf("[NS] done delta=%d ms\n",
           (int)((t2.tv_sec - t1.tv_sec) * 1000 + (t2.tv_nsec - t1.tv_nsec) / 1000000));
    return 0;
}
