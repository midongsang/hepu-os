/* M1 探针：socket —— AF_UNIX socketpair + TCP 127.0.0.1 回环 */
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <sys/wait.h>
#include <pthread.h>


static int unix_pair(void)
{
    int sv[2], fails = 0;
    char buf[64];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv) != 0) {
        printf("[M1:sock] FAIL socketpair\n");
        return 1;
    }
    if (write(sv[0], "hepu", 5) != 5) { printf("[M1:sock] FAIL write\n"); fails++; }
    memset(buf, 0, sizeof(buf));
    if (read(sv[1], buf, sizeof(buf)) != 5 || strcmp(buf, "hepu") != 0) {
        printf("[M1:sock] FAIL read '%s'\n", buf); fails++;
    }
    close(sv[0]); close(sv[1]);
    return fails;
}

static int g_lfd;
static int g_child_err;

static void *server_thread(void *arg)
{
    (void)arg;
    char buf[64];
    int afd = -1;
    for (int i = 0; i < 300 && afd < 0; i++) {
        afd = accept(g_lfd, NULL, NULL);
        if (afd < 0) { for (volatile int k=0;k<300000;k++); }
    }
    if (afd < 0) { g_child_err = 2; return NULL; }
    ssize_t n = 0;
    for (int i = 0; i < 300 && n <= 0; i++) { n = read(afd, buf, sizeof(buf)); if (n <= 0) { for (volatile int k=0;k<300000;k++); } }
    if (n <= 0) { g_child_err = 4; close(afd); return NULL; }
    /* 回显：读到的 n 字节原样写回客户端，TCP echo 的最后一步 */
    { ssize_t w = write(afd, buf, n); if (w != n) g_child_err = 3; }
    close(afd);
    return NULL;
}

static int tcp_loop(void)
{
    int cfd, fails = 0;
    struct sockaddr_in addr;
    char buf[64];

    g_lfd = socket(AF_INET, SOCK_STREAM, 0);
    if (g_lfd < 0) { printf("[M1:sock] FAIL tcp socket\n"); return 1; }
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    if (bind(g_lfd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        printf("[M1:sock] FAIL bind\n"); close(g_lfd); return 1;
    }
    if (listen(g_lfd, 4) != 0) { printf("[M1:sock] FAIL listen\n"); close(g_lfd); return 1; }

    struct sockaddr_in got;
    unsigned int glen = sizeof(got);
    if (getsockname(g_lfd, (struct sockaddr *)&got, &glen) != 0) {
        printf("[M1:sock] FAIL getsockname\n"); close(g_lfd); return 1;
    }
    if (ntohs(got.sin_port) == 0) {
        printf("[M1:sock] FAIL bind port 0 not assigned\n"); close(g_lfd); return 1;
    }


    pthread_t th;
    if (pthread_create(&th, NULL, server_thread, NULL) != 0) {
        printf("[M1:sock] FAIL server thread\n"); close(g_lfd); return 1;
    }


    cfd = socket(AF_INET, SOCK_STREAM, 0);
    if (cfd < 0) { printf("[M1:sock] FAIL tcp socket2\n"); close(g_lfd); return 1; }
    if (connect(cfd, (struct sockaddr *)&got, sizeof(got)) != 0) {
        printf("[M1:sock] FAIL connect port=%u\n", (unsigned)ntohs(got.sin_port));
        close(cfd); close(g_lfd); return 1;
    }
    { ssize_t w = write(cfd, "ping", 5); if (w != 5) { printf("[M1:sock] FAIL tcp write\n"); fails++; } }
    memset(buf, 0, sizeof(buf));
    ssize_t rn = 0;
    for (int i = 0; i < 300 && rn <= 0; i++) { rn = read(cfd, buf, sizeof(buf)); if (rn <= 0) { for (volatile int k=0;k<300000;k++); } }

    if (rn != 5 || strcmp(buf, "ping") != 0) {
        printf("[M1:sock] FAIL tcp echo '%s'\n", buf); fails++;
    }

    close(cfd); close(g_lfd);
    pthread_join(th, NULL);
    if (g_child_err) { printf("[M1:sock] FAIL server accept\n"); fails++; }
    return fails ? 1 : 0;
}

int main(void)
{
    printf("==== sock_test ====\n");
    int u = unix_pair();
    int t = tcp_loop();
    printf("[M1:sock] unix=%s tcp=%s\n", u ? "FAIL" : "PASS", t ? "FAIL" : "PASS");
    int fails = u + t;
    printf("[M1:sock] RESULT: %s\n", fails ? "FAIL" : "PASS");
    return fails ? 1 : 0;
}
