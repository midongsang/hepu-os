/* hepu-rm: minimal static rm for HepuOS session scripts.
 * 背景: 测试根分区缺 /bin/rm，/bin/busybox 无法被 HepuOS exec 读取；
 * xash-session.sh 清理 /tmp/.X0-lock 需要可靠 unlink，否则下次启动 Xorg 会因
 * 残留锁文件报 "Server is already active for display 0"。
 * 支持: hepu-rm [-f] [-r] PATH...（-f 忽略不存在/失败；目录递归删除）。
 */
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int rm_one(const char *path, int force)
{
    struct stat st;
    if (lstat(path, &st) != 0) {
        if (force && errno == ENOENT) return 0;
        fprintf(stderr, "hepu-rm: %s: %s\n", path, strerror(errno));
        return force ? 0 : 1;
    }
    if (S_ISDIR(st.st_mode)) {
        DIR *d = opendir(path);
        if (!d) {
            fprintf(stderr, "hepu-rm: %s: %s\n", path, strerror(errno));
            return force ? 0 : 1;
        }
        int rc = 0;
        struct dirent *e;
        while ((e = readdir(d)) != NULL) {
            if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
            char child[1024];
            if ((size_t)snprintf(child, sizeof(child), "%s/%s", path, e->d_name) >= sizeof(child)) {
                fprintf(stderr, "hepu-rm: path too long: %s/%s\n", path, e->d_name);
                rc = 1;
                continue;
            }
            if (rm_one(child, force)) rc = 1;
        }
        closedir(d);
        if (rmdir(path) != 0) {
            fprintf(stderr, "hepu-rm: %s: %s\n", path, strerror(errno));
            if (!force) rc = 1;
        }
        return rc;
    }
    if (unlink(path) != 0) {
        fprintf(stderr, "hepu-rm: %s: %s\n", path, strerror(errno));
        return force ? 0 : 1;
    }
    return 0;
}

int main(int argc, char **argv)
{
    int force = 0, i = 1, rc = 0;
    for (; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
        if (!strcmp(argv[i], "--")) { i++; break; }
        for (const char *p = argv[i] + 1; *p; p++) {
            if (*p == 'f') force = 1;
            else if (*p == 'r' || *p == 'R') { /* 递归行为始终启用 */ }
            else {
                fprintf(stderr, "hepu-rm: unsupported option -%c\n", *p);
                return 2;
            }
        }
    }
    if (i >= argc) {
        fprintf(stderr, "usage: hepu-rm [-f] [-r] PATH...\n");
        return 2;
    }
    for (; i < argc; i++) {
        if (rm_one(argv[i], force)) rc = 1;
    }
    return rc;
}
