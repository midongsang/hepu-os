/* hbuild v0.1 - HepuOS native project builder (static musl, TinyCC target). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/wait.h>

#define HB_VERSION "0.1.0"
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
} hb_config_t;

static void hb_usage(void)
{
    printf("hbuild %s - HepuOS native project builder\n", HB_VERSION);
    printf("usage:\n");
    printf("  hbuild init [name]     create a hello-cli project (default: hello)\n");
    printf("  hbuild build           parse hepu.json and build\n");
    printf("  hbuild run [args...]   run built output\n");
    printf("  hbuild clean           remove build outputs\n");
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

static int run_process(char *const av[])
{
    fflush(NULL);
    pid_t pid = fork();
    if (pid < 0) {
        fprintf(stderr, "hbuild: fork failed: %s\n", strerror(errno));
        return -1;
    }
    if (pid == 0) {
        char *envp[] = { "PATH=/bin:/usr/bin", "HOME=/root", "TERM=linux", NULL };
        execve(av[0], av, envp);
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

static void add_arg(char *av[], int *argc, char *s)
{
    if (*argc < HB_MAX_ARGS - 1) av[(*argc)++] = s;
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
            add_arg(av, &ac, "/usr/bin/hepu-cc");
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
            int rc = run_process(av);
            if (rc != 0) {
                fprintf(stderr, "hbuild: compile failed (%s): rc=%d\n", cfg->sources[i], rc);
                return 1;
            }
        }
        char *av[HB_MAX_ARGS];
        int ac = 0;
        add_arg(av, &ac, "/usr/bin/hepu-cc");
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
        add_arg(av, &ac, "/usr/bin/hepu-cc");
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
        add_arg(av, &ac, "-o");
        add_arg(av, &ac, (char *)cfg->output);
        add_arg(av, &ac, NULL);
        av[ac - 1] = 0;
        printf("[hbuild] cc -o %s (%d source(s))\n", cfg->output, cfg->nsources);
        int rc = run_process(av);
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
    printf("[hbuild] built %s size=%llu fnv1a64=%016llx\n", cfg->output, size, hash);
    return 0;
}

static int do_run(const hb_config_t *cfg, int argc, char **argv)
{
    char *av[HB_MAX_ARGS];
    int ac = 0;
    add_arg(av, &ac, (char *)cfg->output);
    for (int i = 2; i < argc; i++) add_arg(av, &ac, argv[i]);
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

static int do_pack(const hb_config_t *cfg, const char *out_arg)
{
    if (strcmp(cfg->type, "executable")) {
        fprintf(stderr, "hbuild: pack currently requires an executable project\n");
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
    if (mkdir(stage, 0755) < 0 && errno != EEXIST) {
        fprintf(stderr, "hbuild: cannot create %s: %s\n", stage, strerror(errno));
        return 1;
    }
    char bindir[HB_MAX_PATH], elfpath[HB_MAX_PATH], mpath[HB_MAX_PATH];
    snprintf(bindir, sizeof(bindir), "%s/bin", stage);
    if (mkdir(bindir, 0755) < 0 && errno != EEXIST) {
        fprintf(stderr, "hbuild: cannot create %s: %s\n", bindir, strerror(errno));
        return 1;
    }
    snprintf(elfpath, sizeof(elfpath), "%s/bin/%s", stage, cfg->name);
    snprintf(mpath, sizeof(mpath), "%s/manifest.json", stage);
    if (copy_file_mode(cfg->output, elfpath, 0755) < 0) {
        fprintf(stderr, "hbuild: copy ELF to staging failed: %s\n", strerror(errno));
        return 1;
    }
    char manifest[2048];
    snprintf(manifest, sizeof(manifest),
        "{\n"
        "  \"app_id\": \"com.hepu.%s\",\n"
        "  \"app_name\": \"%s\",\n"
        "  \"version\": \"%s\",\n"
        "  \"version_code\": 1,\n"
        "  \"abi\": \"hepu-elf64\",\n"
        "  \"entry\": \"bin/%s\",\n"
        "  \"min_os_version\": \"0.69.1\",\n"
        "  \"target_arch\": [\"x86_64\"],\n"
        "  \"permissions\": [],\n"
        "  \"sandbox\": {\"network\": \"deny\", \"filesystem\": \"isolated\", \"ipc\": \"none\"}\n"
        "}\n", cfg->name, cfg->name, cfg->version, cfg->name);
    if (write_file(mpath, manifest) < 0) {
        fprintf(stderr, "hbuild: write staging manifest failed: %s\n", strerror(errno));
        return 1;
    }
    char *av[8];
    int ac = 0;
    av[ac++] = "/usr/bin/hug";
    av[ac++] = "pack";
    av[ac++] = (char *)stage;
    av[ac++] = outpath;
    av[ac] = NULL;
    printf("[hbuild] hug pack %s -> %s\n", stage, outpath);
    int rc = run_process(av);
    unlink(mpath);
    unlink(elfpath);
    rmdir(bindir);
    rmdir(stage);
    if (rc != 0) {
        fprintf(stderr, "hbuild: hug pack failed: rc=%d\n", rc);
        return 1;
    }
    printf("[hbuild] packed %s\n", outpath);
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
    hb_config_t cfg;
    if (load_config(&cfg, "hepu.json") < 0) {
        fprintf(stderr, "hbuild: run from a project directory containing hepu.json\n");
        return 1;
    }
    if (!strcmp(argv[1], "build")) return do_build(&cfg);
    if (!strcmp(argv[1], "run")) return do_run(&cfg, argc, argv);
    if (!strcmp(argv[1], "clean")) return do_clean(&cfg);
    if (!strcmp(argv[1], "pack")) {
        return do_pack(&cfg, argc >= 3 ? argv[2] : NULL);
    }
    fprintf(stderr, "hbuild: unknown command '%s'\n", argv[1]);
    hb_usage();
    return 1;
}