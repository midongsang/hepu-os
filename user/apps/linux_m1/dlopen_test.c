/* M1 探针：dlopen/dlsym/dlclose —— 加载真实 .so 并调用 */
#include <stdio.h>
#include <dlfcn.h>

int main(void)
{
    int fails = 0;
    const char *path = "/lib/libm1probe.so";

    void *h = dlopen(path, RTLD_NOW);
    if (!h) {
        printf("[M1:dlopen] FAIL dlopen %s: %s\n", path, dlerror());
        printf("[M1:dlopen] RESULT: FAIL\n");
        return 1;
    }

    int (*fn)(int) = (int (*)(int))dlsym(h, "m1_probe_value");
    if (!fn) {
        printf("[M1:dlopen] FAIL dlsym: %s\n", dlerror());
        fails++;
    } else {
        int v = fn(1);
        if (v != 8) {
            printf("[M1:dlopen] FAIL call value=%d expect=8\n", v);
            fails++;
        }
        v = fn(2);
        if (v != 10) {
            printf("[M1:dlopen] FAIL call2 value=%d expect=10\n", v);
            fails++;
        }
    }

    int *calls = (int *)dlsym(h, "m1probe_calls");
    int calls_now = calls ? *calls : -1;   /* dlclose 会 unmap .so，先取值 */
    if (calls_now != 2) {
        printf("[M1:dlopen] FAIL global check calls=%d\n", calls_now);
        fails++;
    }

    if (dlclose(h) != 0) {
        printf("[M1:dlopen] FAIL dlclose: %s\n", dlerror());
        fails++;
    }

    printf("[M1:dlopen] so=%s calls=%d\n", path, calls_now);
    printf("[M1:dlopen] RESULT: %s\n", fails ? "FAIL" : "PASS");
    return fails ? 1 : 0;
}
