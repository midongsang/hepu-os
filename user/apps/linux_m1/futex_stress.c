/* M1/C1 探针：64 位 futex 按线程阻塞
 * 1) 4 线程 × 100000 次互斥累计，要求精确等于 400000；
 * 2) pthread 条件变量等待/广播 + pthread_cond_timedwait 实时钟超时；
 * 3) 直接 syscall：FUTEX_WAIT 相对超时、FUTEX_WAIT_BITSET 绝对超时；
 * 4) 等待线程不阻塞主线程，FUTEX_WAKE 真正唤醒并返回 0；
 * 5) WAIT_BITSET/WAKE_BITSET 按位选择性唤醒（只唤醒匹配位掩码的 waiter）。 */
#define _GNU_SOURCE
#include <stdio.h>
#include <pthread.h>
#include <stdint.h>
#include <errno.h>
#include <time.h>
#include <unistd.h>
#include <sys/syscall.h>
#include <linux/futex.h>

#ifndef FUTEX_WAIT_BITSET
#define FUTEX_WAIT_BITSET 9
#endif
#ifndef FUTEX_WAKE_BITSET
#define FUTEX_WAKE_BITSET 10
#endif
#ifndef FUTEX_PRIVATE_FLAG
#define FUTEX_PRIVATE_FLAG 128
#endif
#ifndef FUTEX_BITSET_MATCH_ANY
#define FUTEX_BITSET_MATCH_ANY 0xffffffffu
#endif

#define NTHREAD 4
#define NLOOP   100000

static uint64_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)ts.tv_nsec / 1000000ULL;
}

static int join_expect(pthread_t t, const char *tag)
{
    int r = pthread_join(t, NULL);
    if (r != 0) {
        printf("[M1:futex] FAIL join %s r=%d\n", tag, r);
        return 1;
    }
    return 0;
}

static void spin_ms(uint64_t ms, volatile uint64_t *progress)
{
    uint64_t t0 = now_ms();
    uint64_t v = 0;
    while (now_ms() - t0 < ms) {
        for (int i = 0; i < 200000; i++) v++;
    }
    if (progress) *progress += v;
}

/* ---- 1. 互斥累计 ---- */
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static long g_counter;

static void *mutex_worker(void *arg)
{
    (void)arg;
    for (int i = 0; i < NLOOP; i++) {
        pthread_mutex_lock(&g_lock);
        g_counter++;
        pthread_mutex_unlock(&g_lock);
    }
    return NULL;
}

/* ---- 2. 条件变量 ---- */
static pthread_mutex_t cv_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t  cv_cond = PTHREAD_COND_INITIALIZER;
static int cv_waiting;
static int cv_go;
static int cv_done;

static void *cond_worker(void *arg)
{
    (void)arg;
    pthread_mutex_lock(&cv_lock);
    cv_waiting++;
    /* 同一条件变量上主线程等 cv_waiting、worker 等 cv_go。POSIX 允许
     * pthread_cond_signal 唤醒任意等待者，若唤醒的是尚未通过谓词检查的
     * 另一个 worker，主线程的唤醒会被消费掉；这里必须用 broadcast。 */
    pthread_cond_broadcast(&cv_cond);
    while (!cv_go)
        pthread_cond_wait(&cv_cond, &cv_lock);
    cv_done++;
    pthread_cond_broadcast(&cv_cond);
    pthread_mutex_unlock(&cv_lock);
    return NULL;
}

/* ---- 4. 等待不阻塞兄弟 + 真正唤醒 ---- */
static int gate_word;
static volatile int gate_phase;
static volatile long gate_ret = 999;
static volatile int gate_errno;
static volatile int gate_done;

static void *gate_waiter(void *arg)
{
    (void)arg;
    gate_phase = 1;
    __sync_synchronize();
    struct timespec ts = { 2, 0 };
    errno = 0;
    long r = syscall(SYS_futex, &gate_word, FUTEX_WAIT | FUTEX_PRIVATE_FLAG,
                     0, &ts, NULL, 0);
    gate_errno = errno;
    gate_ret = r;
    gate_phase = 2;
    __sync_synchronize();
    gate_done = 1;
    return NULL;
}

/* ---- 5. bitset 选择性唤醒 ---- */
static int bw_word;
static volatile int bw_phase[2];
static volatile long bw_ret[2];
static volatile int bw_errno[2];

struct bw_arg { int idx; uint32_t bits; };

static void *bitset_waiter(void *arg)
{
    struct bw_arg *a = (struct bw_arg *)arg;
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    ts.tv_sec += 2;                 /* 绝对超时 2s；正常应被 wake 提前唤醒 */
    bw_phase[a->idx] = 1;
    __sync_synchronize();
    errno = 0;
    long r = syscall(SYS_futex, &bw_word,
                     FUTEX_WAIT_BITSET | FUTEX_PRIVATE_FLAG,
                     0, &ts, NULL, a->bits);
    bw_errno[a->idx] = errno;
    bw_ret[a->idx] = r;
    bw_phase[a->idx] = 2;
    __sync_synchronize();
    return NULL;
}

int main(void)
{
    int fails = 0;

    /* 1. 4×100000 互斥累计 */
    pthread_t th[NTHREAD];
    for (int i = 0; i < NTHREAD; i++) {
        if (pthread_create(&th[i], NULL, mutex_worker, NULL) != 0) {
            printf("[M1:futex] FAIL pthread_create %d\n", i);
            return 1;
        }
    }
    for (int i = 0; i < NTHREAD; i++) fails += join_expect(th[i], "mutex");
    if (g_counter != (long)NTHREAD * NLOOP) {
        printf("[M1:futex] FAIL counter=%ld expect=%ld\n", g_counter, (long)NTHREAD * NLOOP);
        fails++;
    }

    /* 2. 条件变量 wait/broadcast */
    pthread_t cw[2];
    cv_waiting = cv_go = cv_done = 0;
    for (int i = 0; i < 2; i++) {
        if (pthread_create(&cw[i], NULL, cond_worker, NULL) != 0) {
            printf("[M1:futex] FAIL cond pthread_create %d\n", i);
            return 1;
        }
    }
    pthread_mutex_lock(&cv_lock);
    while (cv_waiting < 2)
        pthread_cond_wait(&cv_cond, &cv_lock);
    cv_go = 1;
    pthread_cond_broadcast(&cv_cond);
    while (cv_done < 2)
        pthread_cond_wait(&cv_cond, &cv_lock);
    pthread_mutex_unlock(&cv_lock);
    for (int i = 0; i < 2; i++) fails += join_expect(cw[i], "cond");
    if (cv_done != 2) {
        printf("[M1:futex] FAIL cond done=%d\n", cv_done);
        fails++;
    }

    /* 3a. FUTEX_WAIT 相对超时 = 100ms，返回 -1/ETIMEDOUT */
    int fw = 0;
    struct timespec rel = { 0, 100 * 1000 * 1000 };
    uint64_t t0 = now_ms();
    errno = 0;
    long r = syscall(SYS_futex, &fw, FUTEX_WAIT | FUTEX_PRIVATE_FLAG, 0, &rel, NULL, 0);
    int e = errno;
    uint64_t dt_rel = now_ms() - t0;
    if (r != -1 || e != ETIMEDOUT || dt_rel < 50 || dt_rel > 5000) {
        printf("[M1:futex] FAIL wait relative r=%ld errno=%d dt=%llu\n",
               r, e, (unsigned long long)dt_rel);
        fails++;
    }

    /* 3b. FUTEX_WAIT_BITSET 绝对 monotonic 超时 = 120ms */
    struct timespec abs;
    clock_gettime(CLOCK_MONOTONIC, &abs);
    abs.tv_nsec += 120 * 1000 * 1000;
    if (abs.tv_nsec >= 1000000000L) { abs.tv_sec++; abs.tv_nsec -= 1000000000L; }
    t0 = now_ms();
    errno = 0;
    r = syscall(SYS_futex, &fw, FUTEX_WAIT_BITSET | FUTEX_PRIVATE_FLAG,
                0, &abs, NULL, FUTEX_BITSET_MATCH_ANY);
    e = errno;
    uint64_t dt_abs = now_ms() - t0;
    if (r != -1 || e != ETIMEDOUT || dt_abs < 50 || dt_abs > 5000) {
        printf("[M1:futex] FAIL wait bitset r=%ld errno=%d dt=%llu\n",
               r, e, (unsigned long long)dt_abs);
        fails++;
    }

    /* 3c. pthread_cond_timedwait 绝对 CLOCK_REALTIME 超时 = 200ms */
    pthread_mutex_lock(&cv_lock);
    struct timespec cabs;
    clock_gettime(CLOCK_REALTIME, &cabs);
    cabs.tv_nsec += 200 * 1000 * 1000;
    if (cabs.tv_nsec >= 1000000000L) { cabs.tv_sec++; cabs.tv_nsec -= 1000000000L; }
    t0 = now_ms();
    int cr = pthread_cond_timedwait(&cv_cond, &cv_lock, &cabs);
    uint64_t dt_cv = now_ms() - t0;
    pthread_mutex_unlock(&cv_lock);
    if (cr != ETIMEDOUT || dt_cv < 50 || dt_cv > 5000) {
        printf("[M1:futex] FAIL cond timedwait r=%d dt=%llu\n",
               cr, (unsigned long long)dt_cv);
        fails++;
    }

    /* 4. 等待线程阻塞 2s，但主线程 100ms 内照常运行并能把它唤醒 */
    gate_word = 0; gate_phase = 0; gate_ret = 999; gate_errno = 0; gate_done = 0;
    pthread_t gw;
    if (pthread_create(&gw, NULL, gate_waiter, NULL) != 0) {
        printf("[M1:futex] FAIL gate create\n");
        return 1;
    }
    { uint64_t wend = now_ms() + 2000;
      while (gate_phase < 1 && now_ms() < wend) { }
      if (gate_phase < 1) { printf("[M1:futex] FAIL waiter never started\n"); fails++; }
    }
    volatile uint64_t progress = 0;
    uint64_t t_gate = now_ms();
    spin_ms(100, &progress);          /* 主线程在 waiter 等待期间持续推进 */
    int woke = 0;
    for (int tries = 0; tries < 300 && !gate_done; tries++) {
        long w = syscall(SYS_futex, &gate_word, FUTEX_WAKE | FUTEX_PRIVATE_FLAG,
                         1, NULL, NULL, 0);
        if (w > 0) woke += (int)w;
        if (gate_done) break;
        for (volatile int k = 0; k < 10000; k++) { }
    }
    fails += join_expect(gw, "gate");
    uint64_t dt_gate = now_ms() - t_gate;
    if (gate_ret != 0 || gate_errno != 0 || woke < 1 || gate_done != 1 ||
        dt_gate < 80 || dt_gate > 1500 || progress == 0) {
        printf("[M1:futex] FAIL gate ret=%ld errno=%d woke=%d done=%d dt=%llu prog=%llu\n",
               gate_ret, gate_errno, woke, gate_done,
               (unsigned long long)dt_gate, (unsigned long long)progress);
        fails++;
    }

    /* 5. WAKE_BITSET：只唤醒位掩码匹配的 waiter */
    bw_word = 0;
    bw_phase[0] = bw_phase[1] = 0;
    bw_ret[0] = bw_ret[1] = 999;
    bw_errno[0] = bw_errno[1] = 0;
    struct bw_arg b0 = { 0, 0x1u }, b1 = { 1, 0x2u };
    pthread_t bw0, bw1;
    pthread_create(&bw0, NULL, bitset_waiter, &b0);
    pthread_create(&bw1, NULL, bitset_waiter, &b1);
    {
        uint64_t wend = now_ms() + 2000;
        while ((bw_phase[0] < 1 || bw_phase[1] < 1) && now_ms() < wend) { }
        if (bw_phase[0] < 1 || bw_phase[1] < 1) {
            printf("[M1:futex] FAIL bitset waiters not started\n");
            fails++;
        }
    }
    spin_ms(60, NULL);                /* 让两个 waiter 真正进入内核等待 */
    long w1 = syscall(SYS_futex, &bw_word, FUTEX_WAKE_BITSET | FUTEX_PRIVATE_FLAG,
                      1, NULL, NULL, 0x1u);
    { uint64_t wend = now_ms() + 1000;
      while (bw_phase[0] < 2 && now_ms() < wend) { }
    }
    int second_still_waiting = (bw_phase[1] == 1);
    long w2 = syscall(SYS_futex, &bw_word, FUTEX_WAKE_BITSET | FUTEX_PRIVATE_FLAG,
                      1, NULL, NULL, 0x2u);
    { uint64_t wend = now_ms() + 1000;
      while (bw_phase[1] < 2 && now_ms() < wend) { }
    }
    fails += join_expect(bw0, "bitset0");
    fails += join_expect(bw1, "bitset1");
    if (w1 != 1 || !second_still_waiting || w2 != 1 ||
        bw_ret[0] != 0 || bw_ret[1] != 0 ||
        bw_errno[0] != 0 || bw_errno[1] != 0) {
        printf("[M1:futex] FAIL bitset wake w1=%ld w2=%ld phase1=%d ret=%ld/%ld errno=%d/%d\n",
               w1, w2, bw_phase[1], bw_ret[0], bw_ret[1], bw_errno[0], bw_errno[1]);
        fails++;
    }

    printf("[M1:futex] counter=%ld cond=%d rel=%llums abs=%llums cv=%llums gate=%llums\n",
           g_counter, cv_done,
           (unsigned long long)dt_rel, (unsigned long long)dt_abs,
           (unsigned long long)dt_cv, (unsigned long long)dt_gate);
    printf("[M1:futex] RESULT: %s\n", fails ? "FAIL" : "PASS");
    return fails ? 1 : 0;
}
