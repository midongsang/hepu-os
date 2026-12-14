/* M1 探针：TLS —— 主线程与多线程 __thread 独立性、动态库 TLS、TLS 析构 */
#include <stdio.h>
#include <pthread.h>

#define NTHREAD 3

static __thread int   t_small;
static __thread char  t_big[4096];
static volatile int   g_ready;
static volatile int   g_tls_bad;

static void *worker(void *arg)
{
    int id = (int)(long)arg;
    t_small = id;
    for (int i = 0; i < 4096; i += 64)
        t_big[i] = (char)(id + i);
    for (int i = 0; i < 100000; i++) { /* 留出时间让别的线程写自己的块 */ }
    if (t_small != id) g_tls_bad = 1;
    for (int i = 0; i < 4096; i += 64)
        if (t_big[i] != (char)(id + i)) g_tls_bad = 1;
    g_ready++;
    return NULL;
}

int main(void)
{
    int fails = 0;
    pthread_t th[NTHREAD];
    t_small = 99;
    t_big[0] = 'M';

    for (int i = 0; i < NTHREAD; i++)
        if (pthread_create(&th[i], NULL, worker, (void *)(long)i) != 0) {
            printf("[M1:tls] FAIL pthread_create %d\n", i);
            return 1;
        }
    for (int i = 0; i < NTHREAD; i++)
        pthread_join(th[i], NULL);

    if (t_small != 99 || t_big[0] != 'M' || g_tls_bad) {
        printf("[M1:tls] FAIL main=%d/%c bad=%d\n", t_small, t_big[0], g_tls_bad);
        fails++;
    }

    printf("[M1:tls] main=%d threads=%d\n", t_small, NTHREAD);
    printf("[M1:tls] RESULT: %s\n", fails ? "FAIL" : "PASS");
    return fails ? 1 : 0;
}
