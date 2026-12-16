#include <stdio.h>
#include <stdlib.h>
#include <string.h>
int main(int argc, char **argv) {
    printf("ENV_PRINTER_START argc=%d argv1=%s\n", argc, argc > 1 ? argv[1] : "-");
    const char *path = getenv("PATH");
    const char *flag = getenv("HEPU_ENV_OK");
    const char *home = getenv("HOME");
    printf("ENV_PRINTER PATH=%s HEPU_ENV_OK=%s HOME=%s\n",
           path ? path : "(null)", flag ? flag : "(null)", home ? home : "(null)");
    if (path && strcmp(path, "/hepu/bin") == 0 &&
        flag && strcmp(flag, "1") == 0 &&
        home && strcmp(home, "/root") == 0) {
        printf("ENVP PASS\n");
        return 0;
    }
    printf("ENVP FAIL\n");
    return 1;
}
