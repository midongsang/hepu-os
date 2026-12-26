/* hbuild v0.1 - HepuOS native project builder (static musl, TinyCC target).
 * 0.1.1 (M3-A2): 支持 `--target android-arm64`（交叉编译到 aarch64-linux-musl 静态 ELF，供赫普服务安卓端运行）：
 *   编译器取 $HEPU_ANDROID_CC（可按空格带参数，如 "zig cc -target aarch64-linux-musl"），
 *   否则取 $ZIG（或 $HEPU_ZIG）拼出 "<zig> cc -target aarch64-linux-musl"；链接加 -O2 -static -s；
 *   构建后核对产物 ELF e_machine=183(aarch64)；pack 时 manifest 写 target_arch ["arm64"] 与 "session"。 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <dirent.h>

extern char **environ;

#define HB_VERSION "0.2.0"
#define HB_MAX_LIST 32
#define HB_MAX_PATH 256
#define HB_MAX_ARGS 160

typedef struct {
    char name[128];
    char version[32];
    char type[32];              /* executable | static_library */
    char output[HB_MAX_PATH];
    char sources[HB_MAX_LIST][HB_MAX_PATH];
    int nsources;
    char include_dirs[HB_MAX_LIST][HB_MAX_PATH];
    int ninclude_dirs;
    char library_dirs[HB_MAX_LIST][HB_MAX_PATH];
    int nlibrary_dirs;
    char libraries[HB_MAX_LIST][HB_MAX_PATH];
    int nlibraries;
    char cflags[HB_MAX_LIST][HB_MAX_PATH];
    int ncflags;
    char session[32];           /* manifest "session"：none(默认) / display（赫普服务安卓端共享画布） */
    char assets[HB_MAX_LIST][HB_MAX_PATH]; /* 打包时原样复制进安装根目录的项目文件/目录 */
    int nassets;
} hb_config_t;

/* 构建目标：native（默认，/usr/bin/hepu-cc → x86_64）或 android-arm64（外部交叉工具链 → aarch64 静态 ELF） */
static const char *g_target = "native";
static int target_android(void) { return !strcmp(g_target, "android-arm64"); }

static void hb_usage(void)
{
    printf("hbuild %s - HepuOS native project builder\n", HB_VERSION);
    printf("usage:\n");
    printf("  hbuild init [name]     create a hello-cli project (default: hello)\n");
    printf("  hbuild build           parse hepu.json and build\n");
    printf("  hbuild run [args...]   run built output\n");
    printf("  hbuild clean           remove build outputs\n");
    printf("  hbuild pack [out.hug]  build + pack (native=HUG3; android-arm64=HUG2 for now)\n");
    printf("  hbuild release [out.hug] native HUG3: build/pack/verify + write <out>.entry.json\n");
    printf("  --target <t>           build/pack target: native (default, x86_64) | android-arm64\n");
    printf("                         (android-arm64 需 $HEPU_ANDROID_CC 或 $ZIG，见注释)\n");
    printf("  hbuild --version       show version\n");
}

static int write_all_fd(int fd, const char *s, size_t n)
{
    size_t off = 0;
    while (off < n) {
        ssize_t w = write(fd, s + off, n - off);
        if (w < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (w == 0) return -1;
        off += (size_t)w;
    }
    return 0;
}

static int write_file(const char *path, const char *data)
{
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return -1;
    int rc = write_all_fd(fd, data, strlen(data));
    close(fd);
    return rc;
}

static int valid_project_name(const char *s)
{
    if (!s || !s[0] || strlen(s) >= 64) return 0;
    for (const char *p = s; *p; p++) {
        char c = *p;
        int ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                 (c >= '0' && c <= '9') || c == '_' || c == '-';
        if (!ok) return 0;
    }
    return 1;
}

static char *skip_ws(char *p)
{
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    return p;
}

static int parse_json_string(char **pp, char *out, size_t cap)
{
    char *p = skip_ws(*pp);
    if (*p != '"') return -1;
    p++;
    size_t n = 0;
    while (*p && *p != '"') {
        char c = *p++;
        if (c == '\\') {
            char e = *p++;
            if (!e) return -1;
            if (e == 'n') c = '\n';
            else if (e == 't') c = '\t';
            else if (e == 'r') c = '\r';
            else if (e == '"' || e == '\\' || e == '/') c = e;
            else c = e;
        }
        if (n + 1 < cap) out[n++] = c;
        else return -1;
    }
    if (*p != '"') return -1;
    p++;
    out[n] = 0;
    *pp = p;
    return 0;
}

static int skip_json_value(char **pp);

static int skip_json_array(char **pp)
{
    char *p = skip_ws(*pp);
    if (*p != '[') return -1;
    p++;
    p = skip_ws(p);
    if (*p == ']') { *pp = p + 1; return 0; }
    for (;;) {
        char *v = p;
        if (skip_json_value(&v) < 0) return -1;
        p = skip_ws(v);
        if (*p == ',') { p++; continue; }
        if (*p == ']') { *pp = p + 1; return 0; }
        return -1;
    }
}

static int skip_json_object(char **pp)
{
    char *p = skip_ws(*pp);
    if (*p != '{') return -1;
    p++;
    p = skip_ws(p);
    if (*p == '}') { *pp = p + 1; return 0; }
    for (;;) {
        char key[256];
        if (parse_json_string(&p, key, sizeof(key)) < 0) return -1;
        p = skip_ws(p);
        if (*p != ':') return -1;
        p++;
        if (skip_json_value(&p) < 0) return -1;
        p = skip_ws(p);
        if (*p == ',') { p++; continue; }
        if (*p == '}') { *pp = p + 1; return 0; }
        return -1;
    }
}

static int skip_json_value(char **pp)
{
    char *p = skip_ws(*pp);
    if (*p == '"') {
        char tmp[8];
        if (parse_json_string(&p, tmp, sizeof(tmp)) < 0) return -1;
        *pp = p;
        return 0;
    }
    if (*p == '[') return skip_json_array(pp);
    if (*p == '{') return skip_json_object(pp);
    if (!strncmp(p, "true", 4)) { *pp = p + 4; return 0; }
    if (!strncmp(p, "false", 5)) { *pp = p + 5; return 0; }
    if (!strncmp(p, "null", 4)) { *pp = p + 4; return 0; }
    if (*p == '-' || (*p >= '0' && *p <= '9')) {
        if (*p == '-') p++;
        if (*p < '0' || *p > '9') return -1;
        while (*p >= '0' && *p <= '9') p++;
        if (*p == '.') { p++; while (*p >= '0' && *p <= '9') p++; }
        if (*p == 'e' || *p == 'E') {
            p++;
            if (*p == '+' || *p == '-') p++;
            while (*p >= '0' && *p <= '9') p++;
        }
        *pp = p;
        return 0;
    }
    return -1;
}

static int parse_string_array(char **pp, char arr[][HB_MAX_PATH], int max, int *count)
{
    char *p = skip_ws(*pp);
    if (*p != '[') return -1;
    p++;
    p = skip_ws(p);
    *count = 0;
    if (*p == ']') { *pp = p + 1; return 0; }
    for (;;) {
        if (*count >= max) return -1;
        if (parse_json_string(&p, arr[*count], HB_MAX_PATH) < 0) return -1;
        (*count)++;
        p = skip_ws(p);
        if (*p == ',') { p++; continue; }
        if (*p == ']') { *pp = p + 1; return 0; }
        return -1;
    }
}

static int load_config(hb_config_t *cfg, const char *path)
{
    memset(cfg, 0, sizeof(*cfg));
    strcpy(cfg->name, "app");
    strcpy(cfg->version, "0.1.0");
    strcpy(cfg->type, "executable");
    strcpy(cfg->session, "none");

    int fd = open(path, O_RDONLY);
    if (fd < 0) {
        fprintf(stderr, "hbuild: cannot open %s: %s\n", path, strerror(errno));
        return -1;
    }
    size_t cap = 65536;
    char *buf = (char *)malloc(cap + 1);
    if (!buf) { close(fd); return -1; }
    size_t len = 0;
    for (;;) {
        if (len >= cap) { fprintf(stderr, "hbuild: %s too large\n", path); free(buf); close(fd); return -1; }
        ssize_t r = read(fd, buf + len, cap - len);
        if (r < 0) {
            if (errno == EINTR) continue;
            fprintf(stderr, "hbuild: read %s failed: %s\n", path, strerror(errno));
            free(buf); close(fd); return -1;
        }
        if (r == 0) break;
        len += (size_t)r;
    }
    close(fd);
    buf[len] = 0;

    char *p = skip_ws(buf);
    if (*p != '{') { fprintf(stderr, "hbuild: %s: expected JSON object\n", path); free(buf); return -1; }
    p++;
    p = skip_ws(p);
    if (*p != '}') {
        for (;;) {
            char key[128];
            if (parse_json_string(&p, key, sizeof(key)) < 0) goto bad_json;
            p = skip_ws(p);
            if (*p != ':') goto bad_json;
            p++;
            p = skip_ws(p);
            if (!strcmp(key, "name")) {
                if (parse_json_string(&p, cfg->name, sizeof(cfg->name)) < 0) goto bad_json;
            } else if (!strcmp(key, "version")) {
                if (parse_json_string(&p, cfg->version, sizeof(cfg->version)) < 0) goto bad_json;
            } else if (!strcmp(key, "type")) {
                if (parse_json_string(&p, cfg->type, sizeof(cfg->type)) < 0) goto bad_json;
            } else if (!strcmp(key, "output")) {
                if (parse_json_string(&p, cfg->output, sizeof(cfg->output)) < 0) goto bad_json;
            } else if (!strcmp(key, "sources")) {
                if (parse_string_array(&p, cfg->sources, HB_MAX_LIST, &cfg->nsources) < 0) goto bad_json;
            } else if (!strcmp(key, "include_dirs")) {
                if (parse_string_array(&p, cfg->include_dirs, HB_MAX_LIST, &cfg->ninclude_dirs) < 0) goto bad_json;
            } else if (!strcmp(key, "library_dirs")) {
                if (parse_string_array(&p, cfg->library_dirs, HB_MAX_LIST, &cfg->nlibrary_dirs) < 0) goto bad_json;
            } else if (!strcmp(key, "libraries")) {
                if (parse_string_array(&p, cfg->libraries, HB_MAX_LIST, &cfg->nlibraries) < 0) goto bad_json;
            } else if (!strcmp(key, "cflags")) {
                if (parse_string_array(&p, cfg->cflags, HB_MAX_LIST, &cfg->ncflags) < 0) goto bad_json;
            } else if (!strcmp(key, "session")) {
                if (parse_json_string(&p, cfg->session, sizeof(cfg->session)) < 0) goto bad_json;
            } else if (!strcmp(key, "assets")) {
                if (parse_string_array(&p, cfg->assets, HB_MAX_LIST, &cfg->nassets) < 0) goto bad_json;
            } else {
                if (skip_json_value(&p) < 0) goto bad_json;
            }
            p = skip_ws(p);
            if (*p == ',') { p++; continue; }
            if (*p == '}') break;
            goto bad_json;
        }
    }
    free(buf);
    if (cfg->nsources == 0) {
        strcpy(cfg->sources[0], "src/main.c");
        cfg->nsources = 1;
    }
    if (!cfg->output[0]) {
        if (!strcmp(cfg->type, "static_library")) {
            snprintf(cfg->output, sizeof(cfg->output), "build/lib%s.a", cfg->name);
        } else {
            snprintf(cfg->output, sizeof(cfg->output), "build/%s", cfg->name);
        }
    }
    if (strcmp(cfg->type, "executable") && strcmp(cfg->type, "static_library")) {
        fprintf(stderr, "hbuild: unsupported type '%s'\n", cfg->type);
        return -1;
    }
    return 0;

bad_json:
    fprintf(stderr, "hbuild: malformed JSON in %s near: %.24s\n", path, p);
    free(buf);
    return -1;
}

static int ensure_parent_dirs(const char *path)
{
    char tmp[HB_MAX_PATH];
    size_t n = strlen(path);
    if (n >= sizeof(tmp)) return -1;
    strcpy(tmp, path);
    for (size_t i = 1; i < n; i++) {
        if (tmp[i] == '/') {
            tmp[i] = 0;
            if (mkdir(tmp, 0755) < 0 && errno != EEXIST) return -1;
            tmp[i] = '/';
        }
    }
    return 0;
}

static int run_process_ex(char *const av[], int inherit_env)
{
    fflush(NULL);
    pid_t pid = fork();
    if (pid < 0) {
        fprintf(stderr, "hbuild: fork failed: %s\n", strerror(errno));
        return -1;
    }
    if (pid == 0) {
        char *envp[] = { "PATH=/bin:/usr/bin", "HOME=/root", "TERM=linux", NULL };
        execve(av[0], av, inherit_env && environ ? environ : envp);
        fprintf(stderr, "hbuild: exec %s failed: %s\n", av[0], strerror(errno));
        _exit(127);
    }
    int st = 0;
    pid_t r;
    do {
        r = waitpid(pid, &st, 0);
    } while (r < 0 && errno == EINTR);
    if (r < 0) {
        fprintf(stderr, "hbuild: waitpid failed: %s\n", strerror(errno));
        return -1;
    }
    if (WIFEXITED(st)) return WEXITSTATUS(st);
    if (WIFSIGNALED(st)) return 128 + WTERMSIG(st);
    return 1;
}

static int run_process(char *const av[])
{
    return run_process_ex(av, 0);
}

static void add_arg(char *av[], int *argc, char *s)
{
    if (*argc < HB_MAX_ARGS - 1) av[(*argc)++] = s;
}

/* 编译命令前缀（返回 0 成功；android 目标缺工具链返回 -1 并打印原因） */
static char g_cc_argbuf[8][HB_MAX_PATH];
static int g_cc_argn;
static int cc_prefix(char *av[], int *ac)
{
    if (!target_android()) {
        const char *ncc = getenv("HEPU_CC");
        add_arg(av, ac, (ncc && ncc[0]) ? (char *)ncc : "/usr/bin/hepu-cc");
        return 0;
    }
    if (g_cc_argn > 0) {
        for (int i = 0; i < g_cc_argn; i++) add_arg(av, ac, g_cc_argbuf[i]);
        return 0;
    }
    const char *cc = getenv("HEPU_ANDROID_CC");
    if (cc && cc[0]) {
        /* 按空格切分（最多 8 段） */
        const char *p = cc;
        while (*p && g_cc_argn < 8) {
            while (*p == ' ') p++;
            if (!*p) break;
            const char *q = p;
            while (*q && *q != ' ') q++;
            size_t n = (size_t)(q - p);
            if (n >= HB_MAX_PATH) n = HB_MAX_PATH - 1;
            memcpy(g_cc_argbuf[g_cc_argn], p, n);
            g_cc_argbuf[g_cc_argn][n] = 0;
            g_cc_argn++;
            p = q;
        }
    } else {
        const char *zig = getenv("ZIG");
        if (!zig || !zig[0]) zig = getenv("HEPU_ZIG");
        if (!zig || !zig[0]) {
            fprintf(stderr, "hbuild: --target android-arm64 需要交叉 C 工具链：请设置 HEPU_ANDROID_CC（如 \"zig cc -target aarch64-linux-musl\"）或 ZIG（zig 可执行文件路径）\n");
            return -1;
        }
        snprintf(g_cc_argbuf[0], HB_MAX_PATH, "%s", zig);
        snprintf(g_cc_argbuf[1], HB_MAX_PATH, "cc");
        snprintf(g_cc_argbuf[2], HB_MAX_PATH, "-target");
        snprintf(g_cc_argbuf[3], HB_MAX_PATH, "aarch64-linux-musl");
        g_cc_argn = 4;
    }
    for (int i = 0; i < g_cc_argn; i++) add_arg(av, ac, g_cc_argbuf[i]);
    return 0;
}

/* 校验产物 ELF 的 e_machine：native 要求 x86_64(62)，android-arm64 要求 aarch64(183) */
static int elf_machine_ok(const char *path, unsigned *em_out)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0) return 0;
    unsigned char h[20];
    ssize_t r = read(fd, h, sizeof(h));
    close(fd);
    if (r < 20 || h[0] != 0x7f || h[1] != 'E' || h[2] != 'L' || h[3] != 'F' || h[4] != 2 || h[5] != 1) return 0;
    unsigned em = (unsigned)h[18] | ((unsigned)h[19] << 8);
    if (em_out) *em_out = em;
    return target_android() ? (em == 183) : (em == 62);
}

static int do_init(const char *name)
{
    if (!valid_project_name(name)) {
        fprintf(stderr, "hbuild: invalid project name '%s'\n", name);
        return 1;
    }
    if (mkdir(name, 0755) < 0) {
        fprintf(stderr, "hbuild: cannot create directory '%s': %s\n", name, strerror(errno));
        return 1;
    }
    char src_dir[HB_MAX_PATH];
    snprintf(src_dir, sizeof(src_dir), "%s/src", name);
    if (mkdir(src_dir, 0755) < 0) {
        fprintf(stderr, "hbuild: cannot create '%s': %s\n", src_dir, strerror(errno));
        return 1;
    }
    char json_path[HB_MAX_PATH], main_path[HB_MAX_PATH];
    snprintf(json_path, sizeof(json_path), "%s/hepu.json", name);
    snprintf(main_path, sizeof(main_path), "%s/src/main.c", name);
    char json[1024];
    snprintf(json, sizeof(json),
        "{\n"
        "  \"name\": \"%s\",\n"
        "  \"version\": \"0.1.0\",\n"
        "  \"type\": \"executable\",\n"
        "  \"sources\": [\"src/main.c\"],\n"
        "  \"include_dirs\": [],\n"
        "  \"library_dirs\": [],\n"
        "  \"libraries\": [],\n"
        "  \"cflags\": [],\n"
        "  \"output\": \"build/%s\"\n"
        "}\n", name, name);
    const char *main_c =
        "#include <stdio.h>\n"
        "\n"
        "int main(void) {\n"
        "    puts(\"HELLO-NATIVE-OK\");\n"
        "    return 0;\n"
        "}\n";
    if (write_file(json_path, json) < 0 || write_file(main_path, main_c) < 0) {
        fprintf(stderr, "hbuild: failed to write template files: %s\n", strerror(errno));
        return 1;
    }
    printf("[hbuild] initialized %s\n", name);
    printf("  %s/hepu.json\n", name);
    printf("  %s/src/main.c\n", name);
    return 0;
}

static int hash_file(const char *path, unsigned long long *out_size, unsigned long long *out_hash)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    unsigned long long h = 1469598103934665603ULL;
    unsigned long long total = 0;
    unsigned char buf[4096];
    for (;;) {
        ssize_t r = read(fd, buf, sizeof(buf));
        if (r < 0) {
            if (errno == EINTR) continue;
            close(fd); return -1;
        }
        if (r == 0) break;
        for (ssize_t i = 0; i < r; i++) {
            h ^= (unsigned long long)buf[i];
            h *= 1099511628211ULL;
        }
        total += (unsigned long long)r;
    }
    close(fd);
    *out_size = total;
    *out_hash = h;
    return 0;
}

static int do_build(const hb_config_t *cfg)
{
    if (mkdir("build", 0755) < 0 && errno != EEXIST) {
        fprintf(stderr, "hbuild: cannot create build/: %s\n", strerror(errno));
        return 1;
    }
    if (ensure_parent_dirs(cfg->output) < 0) {
        fprintf(stderr, "hbuild: cannot create output directory for %s\n", cfg->output);
        return 1;
    }

    printf("[hbuild] %s %s (%s), %d source(s)\n",
           cfg->name, cfg->version, cfg->type, cfg->nsources);

    int is_lib = !strcmp(cfg->type, "static_library");
    char objs[HB_MAX_LIST][HB_MAX_PATH];
    if (is_lib) {
        for (int i = 0; i < cfg->nsources; i++) {
            char *av[HB_MAX_ARGS];
            int ac = 0;
            if (cc_prefix(av, &ac) < 0) return 1;
            if (target_android()) add_arg(av, &ac, "-O2");
            add_arg(av, &ac, "-c");
            add_arg(av, &ac, "-o");
            snprintf(objs[i], sizeof(objs[i]), "build/obj_%d.o", i);
            add_arg(av, &ac, objs[i]);
            char flagbuf[HB_MAX_ARGS][HB_MAX_PATH + 8];
            int fi = 0;
            for (int k = 0; k < cfg->ninclude_dirs && fi < HB_MAX_ARGS; k++) {
                snprintf(flagbuf[fi], sizeof(flagbuf[fi]), "-I%s", cfg->include_dirs[k]);
                add_arg(av, &ac, flagbuf[fi]);
                fi++;
            }
            for (int k = 0; k < cfg->ncflags; k++)
                add_arg(av, &ac, (char *)cfg->cflags[k]);
            add_arg(av, &ac, (char *)cfg->sources[i]);
            add_arg(av, &ac, NULL);
            av[ac - 1] = 0;
            printf("[hbuild] cc -c %s\n", cfg->sources[i]);
            int rc = run_process_ex(av, target_android());
            if (rc != 0) {
                fprintf(stderr, "hbuild: compile failed (%s): rc=%d\n", cfg->sources[i], rc);
                return 1;
            }
        }
        char *av[HB_MAX_ARGS];
        int ac = 0;
        const char *ncc = getenv("HEPU_CC");
        add_arg(av, &ac, (ncc && ncc[0]) ? (char *)ncc : "/usr/bin/hepu-cc");   /* 归档仍用 hepu-cc -ar（或宿主 ar：native 路径不变） */
        add_arg(av, &ac, "-ar");
        add_arg(av, &ac, "rcs");
        add_arg(av, &ac, (char *)cfg->output);
        for (int i = 0; i < cfg->nsources; i++) add_arg(av, &ac, objs[i]);
        add_arg(av, &ac, NULL);
        av[ac - 1] = 0;
        printf("[hbuild] ar rcs %s\n", cfg->output);
        int rc = run_process(av);
        if (rc != 0) {
            fprintf(stderr, "hbuild: archive failed: rc=%d\n", rc);
            return 1;
        }
    } else {
        char *av[HB_MAX_ARGS];
        int ac = 0;
        if (cc_prefix(av, &ac) < 0) return 1;
        if (target_android()) add_arg(av, &ac, "-O2");
        char flagbuf[HB_MAX_ARGS][HB_MAX_PATH + 8];
        int fi = 0;
        for (int k = 0; k < cfg->ncflags; k++)
            add_arg(av, &ac, (char *)cfg->cflags[k]);
        for (int k = 0; k < cfg->ninclude_dirs && fi < HB_MAX_ARGS; k++) {
            snprintf(flagbuf[fi], sizeof(flagbuf[fi]), "-I%s", cfg->include_dirs[k]);
            add_arg(av, &ac, flagbuf[fi]);
            fi++;
        }
        for (int i = 0; i < cfg->nsources; i++)
            add_arg(av, &ac, (char *)cfg->sources[i]);
        for (int k = 0; k < cfg->nlibrary_dirs && fi < HB_MAX_ARGS; k++) {
            snprintf(flagbuf[fi], sizeof(flagbuf[fi]), "-L%s", cfg->library_dirs[k]);
            add_arg(av, &ac, flagbuf[fi]);
            fi++;
        }
        for (int k = 0; k < cfg->nlibraries && fi < HB_MAX_ARGS; k++) {
            snprintf(flagbuf[fi], sizeof(flagbuf[fi]), "-l%s", cfg->libraries[k]);
            add_arg(av, &ac, flagbuf[fi]);
            fi++;
        }
        if (target_android()) {
            add_arg(av, &ac, "-static");
            add_arg(av, &ac, "-s");
        }
        add_arg(av, &ac, "-o");
        add_arg(av, &ac, (char *)cfg->output);
        add_arg(av, &ac, NULL);
        av[ac - 1] = 0;
        printf("[hbuild] cc -o %s (%d source(s), target=%s)\n", cfg->output, cfg->nsources, g_target);
        int rc = run_process_ex(av, target_android());
        if (rc != 0) {
            fprintf(stderr, "hbuild: build failed: rc=%d\n", rc);
            return 1;
        }
    }

    unsigned long long size = 0, hash = 0;
    if (hash_file(cfg->output, &size, &hash) < 0) {
        fprintf(stderr, "hbuild: cannot read output %s: %s\n", cfg->output, strerror(errno));
        return 1;
    }
    if (!strcmp(cfg->type, "executable")) {
        unsigned em = 0;
        if (!elf_machine_ok(cfg->output, &em)) {
            fprintf(stderr, "hbuild: output %s is not an ELF64 %s executable (e_machine=%u)\n",
                    cfg->output, target_android() ? "aarch64" : "x86_64", em);
            return 1;
        }
    }
    printf("[hbuild] built %s size=%llu fnv1a64=%016llx target=%s\n", cfg->output, size, hash, g_target);
    return 0;
}

static int do_run(const hb_config_t *cfg, char **pos, int npos)
{
    if (target_android()) {
        fprintf(stderr, "hbuild: --target android-arm64 的产物不能在构建机直接运行（请装到安卓手机上用赫普服务运行）\n");
        return 1;
    }
    char *av[HB_MAX_ARGS];
    int ac = 0;
    add_arg(av, &ac, (char *)cfg->output);
    for (int i = 0; i < npos; i++) add_arg(av, &ac, pos[i]);
    add_arg(av, &ac, NULL);
    av[ac - 1] = 0;
    fflush(NULL);
    pid_t pid = fork();
    if (pid < 0) {
        fprintf(stderr, "hbuild: fork failed: %s\n", strerror(errno));
        return 1;
    }
    if (pid == 0) {
        char *envp[] = { "PATH=/bin:/usr/bin", "HOME=/root", "TERM=linux", NULL };
        execve(cfg->output, av, envp);
        fprintf(stderr, "hbuild: exec %s failed: %s\n", cfg->output, strerror(errno));
        _exit(127);
    }
    int st = 0;
    pid_t r;
    do {
        r = waitpid(pid, &st, 0);
    } while (r < 0 && errno == EINTR);
    if (r < 0) {
        fprintf(stderr, "hbuild: waitpid failed: %s\n", strerror(errno));
        return 1;
    }
    if (WIFEXITED(st)) return WEXITSTATUS(st);
    if (WIFSIGNALED(st)) return 128 + WTERMSIG(st);
    return 1;
}


static int copy_file_mode(const char *src, const char *dst, mode_t mode)
{
    int in = open(src, O_RDONLY);
    if (in < 0) return -1;
    int out = open(dst, O_WRONLY | O_CREAT | O_TRUNC, mode);
    if (out < 0) { close(in); return -1; }
    char buf[4096];
    int rc = 0;
    for (;;) {
        ssize_t r = read(in, buf, sizeof(buf));
        if (r < 0) {
            if (errno == EINTR) continue;
            rc = -1; break;
        }
        if (r == 0) break;
        size_t off = 0;
        while (off < (size_t)r) {
            ssize_t w = write(out, buf + off, (size_t)r - off);
            if (w < 0) {
                if (errno == EINTR) continue;
                rc = -1; break;
            }
            if (w == 0) { rc = -1; break; }
            off += (size_t)w;
        }
        if (rc < 0) break;
    }
    close(in);
    close(out);
    if (rc == 0) chmod(dst, mode);
    return rc;
}

static int asset_rel_ok(const char *in, char *out, size_t cap)
{
    if (!in || !in[0] || in[0] == '/') return 0;
    size_t n = strlen(in);
    while (n > 1 && in[n - 1] == '/') n--;
    if (n == 0 || n >= cap) return 0;
    memcpy(out, in, n);
    out[n] = 0;
    if (strchr(out, '\\')) return 0;
    size_t seg = 0;
    for (size_t i = 0; i <= n; i++) {
        char c = (i < n) ? out[i] : '/';
        if (c == '/') {
            if (seg == 0) return 0;
            if (seg == 1 && out[i - 1] == '.') return 0;
            if (seg == 2 && out[i - 2] == '.' && out[i - 1] == '.') return 0;
            seg = 0;
        } else {
            seg++;
            if (seg > 255) return 0;
        }
    }
    return 1;
}

static int rm_rf_local(const char *path)
{
    struct stat st;
    if (lstat(path, &st) < 0) return errno == ENOENT ? 0 : -1;
    if (S_ISDIR(st.st_mode)) {
        DIR *d = opendir(path);
        if (!d) return -1;
        struct dirent *e;
        while ((e = readdir(d))) {
            if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
            char child[HB_MAX_PATH * 2];
            if (snprintf(child, sizeof(child), "%s/%s", path, e->d_name) >= (int)sizeof(child)) {
                closedir(d); return -1;
            }
            if (rm_rf_local(child) < 0) { closedir(d); return -1; }
        }
        closedir(d);
        return rmdir(path);
    }
    return unlink(path);
}

static int copy_asset_tree(const char *src, const char *dst)
{
    struct stat st;
    if (lstat(src, &st) < 0) {
        fprintf(stderr, "hbuild: asset %s: %s\n", src, strerror(errno));
        return -1;
    }
    if (S_ISDIR(st.st_mode)) {
        if (mkdir(dst, 0755) < 0 && errno != EEXIST) {
            fprintf(stderr, "hbuild: mkdir %s failed: %s\n", dst, strerror(errno));
            return -1;
        }
        DIR *d = opendir(src);
        if (!d) { fprintf(stderr, "hbuild: opendir %s failed: %s\n", src, strerror(errno)); return -1; }
        struct dirent *e;
        int rc = 0;
        while ((e = readdir(d))) {
            if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
            char s2[HB_MAX_PATH], d2[HB_MAX_PATH];
            if (snprintf(s2, sizeof(s2), "%s/%s", src, e->d_name) >= (int)sizeof(s2) ||
                snprintf(d2, sizeof(d2), "%s/%s", dst, e->d_name) >= (int)sizeof(d2)) {
                fprintf(stderr, "hbuild: asset path too long\n");
                rc = -1; break;
            }
            if (copy_asset_tree(s2, d2) < 0) { rc = -1; break; }
        }
        closedir(d);
        return rc;
    }
    if (S_ISREG(st.st_mode)) {
        if (ensure_parent_dirs(dst) < 0) return -1;
        mode_t mode = (st.st_mode & 0111) ? 0755 : 0644;
        if (copy_file_mode(src, dst, mode) < 0) {
            fprintf(stderr, "hbuild: copy asset %s -> %s failed: %s\n", src, dst, strerror(errno));
            return -1;
        }
        return 0;
    }
    fprintf(stderr, "hbuild: asset %s is not a regular file or directory (symlinks rejected)\n", src);
    return -1;
}

static const char *hbuild_hug_bin(void)
{
    const char *h = getenv("HUG");
    return (h && h[0]) ? h : "/usr/bin/hug";
}

static int do_pack(const hb_config_t *cfg, const char *out_arg)
{
    if (strcmp(cfg->type, "executable")) {
        fprintf(stderr, "hbuild: pack currently requires an executable project\n");
        return 1;
    }
    if (target_android() && cfg->nassets > 0) {
        fprintf(stderr, "hbuild: assets need HUG3; android-arm64 currently packs HUG2 until D3\n");
        return 1;
    }
    if (do_build(cfg) != 0) return 1;

    char outpath[HB_MAX_PATH];
    if (out_arg && out_arg[0]) snprintf(outpath, sizeof(outpath), "%s", out_arg);
    else snprintf(outpath, sizeof(outpath), "build/%s.hug", cfg->name);
    if (ensure_parent_dirs(outpath) < 0) {
        fprintf(stderr, "hbuild: cannot create output directory for %s\n", outpath);
        return 1;
    }

    const char *stage = ".hbuild_pack";
    rm_rf_local(stage);
    if (mkdir(stage, 0755) < 0 && errno != EEXIST) {
        fprintf(stderr, "hbuild: cannot create %s: %s\n", stage, strerror(errno));
        return 1;
    }
    for (int i = 0; i < cfg->nassets; i++) {
        char rel[HB_MAX_PATH], dst[HB_MAX_PATH];
        if (!asset_rel_ok(cfg->assets[i], rel, sizeof(rel))) {
            fprintf(stderr, "hbuild: unsafe asset path '%s' (relative paths only, no ..)\n", cfg->assets[i]);
            rm_rf_local(stage);
            return 1;
        }
        if (snprintf(dst, sizeof(dst), "%s/%s", stage, rel) >= (int)sizeof(dst)) {
            fprintf(stderr, "hbuild: asset path too long: %s\n", cfg->assets[i]);
            rm_rf_local(stage);
            return 1;
        }
        if (copy_asset_tree(cfg->assets[i], dst) < 0) {
            rm_rf_local(stage);
            return 1;
        }
    }
    char bindir[HB_MAX_PATH], elfpath[HB_MAX_PATH], mpath[HB_MAX_PATH];
    snprintf(bindir, sizeof(bindir), "%s/bin", stage);
    if (mkdir(bindir, 0755) < 0 && errno != EEXIST) {
        fprintf(stderr, "hbuild: cannot create %s: %s\n", bindir, strerror(errno));
        rm_rf_local(stage);
        return 1;
    }
    snprintf(elfpath, sizeof(elfpath), "%s/bin/%s", stage, cfg->name);
    snprintf(mpath, sizeof(mpath), "%s/manifest.json", stage);
    if (copy_file_mode(cfg->output, elfpath, 0755) < 0) {
        fprintf(stderr, "hbuild: copy ELF to staging failed: %s\n", strerror(errno));
        rm_rf_local(stage);
        return 1;
    }
    char manifest[2048];
    if (target_android()) {
        /* 安卓端（赫普服务）当前识别的 HUG2 manifest；HUG3 在 D3 接入。 */
        snprintf(manifest, sizeof(manifest),
            "{\n"
            "  \"app_id\": \"com.hepu.%s\",\n"
            "  \"name_zh\": \"%s\",\n"
            "  \"version\": \"%s\",\n"
            "  \"abi\": \"hepu-elf64\",\n"
            "  \"entry\": \"bin/%s\",\n"
            "  \"category\": \"app\",\n"
            "  \"runtime\": \"native64\",\n"
            "  \"session\": \"%s\",\n"
            "  \"min_memory_mb\": 64,\n"
            "  \"target_arch\": [\"arm64\"]\n"
            "}\n", cfg->name, cfg->name, cfg->version, cfg->name, cfg->session);
    } else {
        /* 原生目标写 HUG3：多文件/分块，manifest_version=1 触发 hug pack HUG3。 */
        snprintf(manifest, sizeof(manifest),
            "{\n"
            "  \"manifest_version\": 1,\n"
            "  \"app_id\": \"com.hepu.%s\",\n"
            "  \"app_name\": \"%s\",\n"
            "  \"version\": \"%s\",\n"
            "  \"version_code\": 1,\n"
            "  \"entry\": \"bin/%s\",\n"
            "  \"category\": \"app\",\n"
            "  \"runtime\": \"native64\",\n"
            "  \"session\": \"%s\",\n"
            "  \"min_memory_mb\": 64,\n"
            "  \"target_arch\": [\"x86_64\"]\n"
            "}\n", cfg->name, cfg->name, cfg->version, cfg->name, cfg->session);
    }
    if (write_file(mpath, manifest) < 0) {
        fprintf(stderr, "hbuild: write staging manifest failed: %s\n", strerror(errno));
        rm_rf_local(stage);
        return 1;
    }
    char *av[8];
    int ac = 0;
    const char *hugbin = hbuild_hug_bin();
    av[ac++] = (char *)hugbin;
    av[ac++] = "pack";
    av[ac++] = (char *)stage;
    av[ac++] = outpath;
    av[ac] = NULL;
    printf("[hbuild] hug pack %s -> %s\n", stage, outpath);
    int rc = run_process_ex(av, target_android() || getenv("HUG") != NULL);
    rm_rf_local(stage);
    if (rc != 0) {
        fprintf(stderr, "hbuild: hug pack failed: rc=%d\n", rc);
        return 1;
    }
    printf("[hbuild] packed %s\n", outpath);
    return 0;
}

static int run_capture(char *const av[], const char *outfile, int inherit_env)
{
    fflush(NULL);
    pid_t pid = fork();
    if (pid < 0) {
        fprintf(stderr, "hbuild: fork failed: %s\n", strerror(errno));
        return -1;
    }
    if (pid == 0) {
        int fd = open(outfile, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd < 0) _exit(126);
        if (dup2(fd, 1) < 0) _exit(126);
        close(fd);
        char *envp[] = { "PATH=/bin:/usr/bin", "HOME=/root", "TERM=linux", NULL };
        execve(av[0], av, inherit_env && environ ? environ : envp);
        _exit(127);
    }
    int st = 0;
    pid_t r;
    do { r = waitpid(pid, &st, 0); } while (r < 0 && errno == EINTR);
    if (r < 0) return -1;
    if (WIFEXITED(st)) return WEXITSTATUS(st);
    if (WIFSIGNALED(st)) return 128 + WTERMSIG(st);
    return 1;
}

static char *read_small_file(const char *path)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0) return NULL;
    size_t cap = 65536, len = 0;
    char *buf = (char *)malloc(cap);
    if (!buf) { close(fd); return NULL; }
    for (;;) {
        if (len + 1 >= cap) { free(buf); close(fd); return NULL; }
        ssize_t r = read(fd, buf + len, cap - len - 1);
        if (r < 0) { if (errno == EINTR) continue; free(buf); close(fd); return NULL; }
        if (r == 0) break;
        len += (size_t)r;
    }
    close(fd);
    buf[len] = 0;
    return buf;
}

static const char *meta_key_value(const char *j, const char *key)
{
    char pat[64];
    if (snprintf(pat, sizeof(pat), "\"%s\"", key) >= (int)sizeof(pat)) return NULL;
    const char *p = strstr(j, pat);
    if (!p) return NULL;
    p += strlen(pat);
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    if (*p != ':') return NULL;
    p++;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    return p;
}

static int meta_get_string(const char *j, const char *key, char *out, size_t cap)
{
    const char *p = meta_key_value(j, key);
    if (!p || *p != '"') return -1;
    p++;
    size_t n = 0;
    while (*p && *p != '"') {
        char c = *p++;
        if (c == '\\' && *p) {
            char e = *p++;
            if (e == 'n') c = '\n';
            else if (e == 't') c = '\t';
            else if (e == 'r') c = '\r';
            else c = e;
        }
        if (n + 1 >= cap) return -1;
        out[n++] = c;
    }
    if (*p != '"') return -1;
    out[n] = 0;
    return 0;
}

static int meta_get_num(const char *j, const char *key, unsigned long long *out)
{
    const char *p = meta_key_value(j, key);
    if (!p || *p < '0' || *p > '9') return -1;
    unsigned long long v = 0;
    while (*p >= '0' && *p <= '9') {
        v = v * 10 + (unsigned long long)(*p - '0');
        p++;
    }
    *out = v;
    return 0;
}

static int meta_get_array(const char *j, const char *key, char *out, size_t cap)
{
    const char *p = meta_key_value(j, key);
    if (!p || *p != '[') return -1;
    size_t depth = 0, n = 0;
    int in_str = 0, esc = 0;
    for (; *p; p++) {
        char c = *p;
        if (in_str) {
            if (esc) esc = 0;
            else if (c == '\\') esc = 1;
            else if (c == '"') in_str = 0;
        } else {
            if (c == '"') in_str = 1;
            else if (c == '[') depth++;
            else if (c == ']') {
                if (depth > 0) depth--;
            }
        }
        if (n + 1 >= cap) return -1;
        out[n++] = c;
        if (!in_str && depth == 0 && c == ']') {
            out[n] = 0;
            return 0;
        }
    }
    return -1;
}

static void fput_json_escaped(FILE *f, const char *s)
{
    fputc('"', f);
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        switch (*p) {
        case '"': fputs("\\\"", f); break;
        case '\\': fputs("\\\\", f); break;
        case '\n': fputs("\\n", f); break;
        case '\r': fputs("\\r", f); break;
        case '\t': fputs("\\t", f); break;
        default:
            if (*p < 0x20) fprintf(f, "\\u%04x", (unsigned)*p);
            else fputc(*p, f);
        }
    }
    fputc('"', f);
}

static int do_release(const hb_config_t *cfg, const char *out_arg)
{
    if (target_android()) {
        fprintf(stderr, "hbuild: release currently supports native HUG3 only (android-arm64 HUG3 pending D3)\n");
        return 1;
    }
    if (do_pack(cfg, out_arg) != 0) return 1;
    char outpath[HB_MAX_PATH];
    if (out_arg && out_arg[0]) snprintf(outpath, sizeof(outpath), "%s", out_arg);
    else snprintf(outpath, sizeof(outpath), "build/%s.hug", cfg->name);

    const char *hugbin = hbuild_hug_bin();
    int inh = getenv("HUG") != NULL;
    char *avv[4] = { (char *)hugbin, "verify", outpath, NULL };
    if (run_process_ex(avv, inh) != 0) {
        fprintf(stderr, "hbuild: release verify failed\n");
        return 1;
    }
    const char *metapath = ".hbuild_release_meta.json";
    char *avm[5] = { (char *)hugbin, "info", "--json", outpath, NULL };
    if (run_capture(avm, metapath, inh) != 0) {
        unlink(metapath);
        fprintf(stderr, "hbuild: release metadata query failed (hug info --json)\n");
        return 1;
    }
    char *meta = read_small_file(metapath);
    unlink(metapath);
    if (!meta) { fprintf(stderr, "hbuild: cannot read release metadata\n"); return 1; }

    char format[32] = "hug3", app_id[256] = "", name[256] = "", version[128] = "";
    char sha[80] = "", arch[64] = "", runtime[64] = "native64", session[64] = "none";
    char desc[2200] = "", icon[512] = "", minos[64] = "", archarr[256] = "";
    unsigned long long version_code = 1, size = 0, minmem = 64;
    meta_get_string(meta, "format", format, sizeof(format));
    meta_get_string(meta, "app_id", app_id, sizeof(app_id));
    meta_get_string(meta, "name", name, sizeof(name));
    meta_get_string(meta, "version", version, sizeof(version));
    meta_get_string(meta, "sha256", sha, sizeof(sha));
    meta_get_string(meta, "arch", arch, sizeof(arch));
    meta_get_string(meta, "runtime", runtime, sizeof(runtime));
    meta_get_string(meta, "session", session, sizeof(session));
    meta_get_num(meta, "version_code", &version_code);
    meta_get_num(meta, "size", &size);
    meta_get_num(meta, "min_memory_mb", &minmem);
    int has_desc = meta_get_string(meta, "description", desc, sizeof(desc)) == 0 && desc[0];
    int has_icon = meta_get_string(meta, "icon", icon, sizeof(icon)) == 0 && icon[0];
    int has_minos = meta_get_string(meta, "min_os_version", minos, sizeof(minos)) == 0 && minos[0];
    if (meta_get_array(meta, "target_arch", archarr, sizeof(archarr)) < 0) {
        snprintf(archarr, sizeof(archarr), "[\"%s\"]", arch);
    }
    free(meta);
    if (!app_id[0] || !name[0] || !version[0] || !sha[0] || !size) {
        fprintf(stderr, "hbuild: release metadata missing required fields\n");
        return 1;
    }
    const char *base = strrchr(outpath, '/');
    base = base ? base + 1 : outpath;
    if (!base[0] || !strcmp(base, ".") || !strcmp(base, "..") || strchr(base, '\\')) {
        fprintf(stderr, "hbuild: invalid package filename for repo entry\n");
        return 1;
    }
    char entrypath[HB_MAX_PATH + 32];
    if (snprintf(entrypath, sizeof(entrypath), "%s.entry.json", outpath) >= (int)sizeof(entrypath)) {
        fprintf(stderr, "hbuild: entry output path too long\n");
        return 1;
    }
    FILE *f = fopen(entrypath, "w");
    if (!f) { fprintf(stderr, "hbuild: cannot write %s: %s\n", entrypath, strerror(errno)); return 1; }
    fprintf(f, "{\n");
    fprintf(f, "  \"format\": "); fput_json_escaped(f, format); fprintf(f, ",\n");
    fprintf(f, "  \"app_id\": "); fput_json_escaped(f, app_id); fprintf(f, ",\n");
    fprintf(f, "  \"name\": "); fput_json_escaped(f, name); fprintf(f, ",\n");
    fprintf(f, "  \"version\": "); fput_json_escaped(f, version); fprintf(f, ",\n");
    fprintf(f, "  \"version_code\": %llu,\n", version_code);
    fprintf(f, "  \"entry\": "); fput_json_escaped(f, base); fprintf(f, ",\n");
    fprintf(f, "  \"sha256\": "); fput_json_escaped(f, sha); fprintf(f, ",\n");
    fprintf(f, "  \"size\": %llu,\n", size);
    fprintf(f, "  \"arch\": "); fput_json_escaped(f, arch); fprintf(f, ",\n");
    fprintf(f, "  \"target_arch\": %s,\n", archarr[0] == '[' ? archarr : "[]");
    fprintf(f, "  \"runtime\": "); fput_json_escaped(f, runtime); fprintf(f, ",\n");
    fprintf(f, "  \"session\": "); fput_json_escaped(f, session); fprintf(f, ",\n");
    if (has_desc) { fprintf(f, "  \"description\": "); fput_json_escaped(f, desc); fprintf(f, ",\n"); }
    if (has_icon) { fprintf(f, "  \"icon\": "); fput_json_escaped(f, icon); fprintf(f, ",\n"); }
    if (has_minos) { fprintf(f, "  \"min_os_version\": "); fput_json_escaped(f, minos); fprintf(f, ",\n"); }
    fprintf(f, "  \"min_memory_mb\": %llu\n", minmem);
    fprintf(f, "}\n");
    fclose(f);
    printf("[hbuild] release entry: %s\n", entrypath);
    return 0;
}

static int do_clean(const hb_config_t *cfg)
{
    if (!strcmp(cfg->type, "static_library")) {
        for (int i = 0; i < cfg->nsources; i++) {
            char obj[HB_MAX_PATH];
            snprintf(obj, sizeof(obj), "build/obj_%d.o", i);
            unlink(obj);
        }
    }
    unlink(cfg->output);
    if (rmdir("build") < 0 && errno != ENOENT && errno != ENOTEMPTY) {
        fprintf(stderr, "hbuild: clean warning: %s\n", strerror(errno));
    }
    printf("[hbuild] clean build/\n");
    return 0;
}

static int set_target(const char *t)
{
    if (!strcmp(t, "native") || !strcmp(t, "x86_64")) { g_target = "native"; return 0; }
    if (!strcmp(t, "android-arm64") || !strcmp(t, "arm64")) { g_target = "android-arm64"; return 0; }
    fprintf(stderr, "hbuild: unknown target '%s' (supported: native | android-arm64)\n", t);
    return -1;
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        hb_usage();
        return 1;
    }
    if (!strcmp(argv[1], "--version") || !strcmp(argv[1], "-v")) {
        printf("hbuild %s\n", HB_VERSION);
        return 0;
    }
    if (!strcmp(argv[1], "init")) {
        const char *name = (argc >= 3) ? argv[2] : "hello";
        return do_init(name);
    }
    /* 抽出 --target <t> / --target=<t>，其余位置参数给 pack/run */
    char *pos[64];
    int npos = 0;
    for (int i = 2; i < argc; i++) {
        if (!strcmp(argv[i], "--target")) {
            if (i + 1 >= argc) { fprintf(stderr, "hbuild: --target needs a value\n"); return 1; }
            if (set_target(argv[++i]) < 0) return 1;
        } else if (!strncmp(argv[i], "--target=", 9)) {
            if (set_target(argv[i] + 9) < 0) return 1;
        } else if (npos < 64) {
            pos[npos++] = argv[i];
        }
    }
    hb_config_t cfg;
    if (load_config(&cfg, "hepu.json") < 0) {
        fprintf(stderr, "hbuild: run from a project directory containing hepu.json\n");
        return 1;
    }
    if (!strcmp(argv[1], "build")) return do_build(&cfg);
    if (!strcmp(argv[1], "run")) return do_run(&cfg, pos, npos);
    if (!strcmp(argv[1], "clean")) return do_clean(&cfg);
    if (!strcmp(argv[1], "pack")) {
        return do_pack(&cfg, npos >= 1 ? pos[0] : NULL);
    }
    if (!strcmp(argv[1], "release")) {
        return do_release(&cfg, npos >= 1 ? pos[0] : NULL);
    }
    fprintf(stderr, "hbuild: unknown command '%s'\n", argv[1]);
    hb_usage();
    return 1;
}