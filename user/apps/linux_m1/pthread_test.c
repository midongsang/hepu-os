/* M1 探针：pthread —— 线程创建/join、互斥量、条件变量、线程局部存储 */
#include <stdio.h>
#include <pthread.h>
#include <string.h>

#define NTHREAD 4
#define NLOOP   2000

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t  g_cond = PTHREAD_COND_INITIALIZER;
static long g_counter;
static int  g_ready;
static __thread int t_tls_id = -1;

static void *worker(void *arg)
{
    int id = (int)(long)arg;
    t_tls_id = id;
    for (int i = 0; i < NLOOP; i++) {
        pthread_mutex_lock(&g_lock);
        g_counter++;
        pthread_mutex_unlock(&g_lock);
    }
    /* 每个线程自检 TLS 不被串改 */
    if (t_tls_id != id) {
        printf("[M1:pthread] FAIL tls id=%d expect=%d\n", t_tls_id, id);
    }
    pthread_mutex_lock(&g_lock);
    g_ready++;
    pthread_cond_signal(&g_cond);
    pthread_mutex_unlock(&g_lock);
    return (void *)(long)(id * 100);
}

int main(void)
{
    pthread_t th[NTHREAD];
    int fails = 0;

    for (int i = 0; i < NTHREAD; i++) {
        if (pthread_create(&th[i], NULL, worker, (void *)(long)i) != 0) {
            printf("[M1:pthread] FAIL pthread_create %d\n", i);
            return 1;
        }
    }

    pthread_mutex_lock(&g_lock);
    while (g_ready < NTHREAD)
        pthread_cond_wait(&g_cond, &g_lock);
    pthread_mutex_unlock(&g_lock);

    for (int i = 0; i < NTHREAD; i++) {
        void *ret = NULL;
        if (pthread_join(th[i], &ret) != 0) {
            printf("[M1:pthread] FAIL pthread_join %d\n", i);
            fails++;
            continue;
        }
        if ((long)ret != i * 100) {
            printf("[M1:pthread] FAIL join ret th%d=%ld\n", i, (long)ret);
            fails++;
        }
    }

    if (g_counter != (long)NTHREAD * NLOOP) {
        printf("[M1:pthread] FAIL counter=%ld expect=%d\n", g_counter, NTHREAD * NLOOP);
        fails++;
    }
    if (t_tls_id != -1) {
        printf("[M1:pthread] FAIL main tls polluted id=%d\n", t_tls_id);
        fails++;
    }

    printf("[M1:pthread] counter=%ld tls=ok threads=%d\n", g_counter, NTHREAD);
    printf("[M1:pthread] RESULT: %s\n", fails ? "FAIL" : "PASS");
    return fails ? 1 : 0;
}
