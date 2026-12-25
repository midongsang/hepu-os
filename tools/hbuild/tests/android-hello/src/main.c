/* M3-A2 测试工程：用 `hbuild build --target android-arm64` 交叉编译，装到安卓手机赫普服务里运行 */
#include <stdio.h>
#include <sys/utsname.h>

int main(void)
{
    struct utsname u;
    if (uname(&u) == 0) printf("HELLO-ANDROID-OK %s %s\n", u.sysname, u.machine);
    else printf("HELLO-ANDROID-OK\n");
    return 0;
}
