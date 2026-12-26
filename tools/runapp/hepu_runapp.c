/* HepuOS hepu-runapp — D2 launch contract helper.
 *
 *   hepu-runapp <app_id>          launch installed app from registry.tsv
 *   hepu-runapp --check <app_id>  verify registry/entry/requires only
 *
 * Reads the 9-column registry written by `hug install`:
 *   app_id name category runtime session entry icon min_memory_mb requires
 * `requires` is a comma-separated list of runtime-* tokens; mismatches print
 * the missing token names (and write /tmp/hepu-runapp.err for the desktop).
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <sys/stat.h>
#include <sys/types.h>

#define REG_MAX (256 * 1024)
#define TOK_MAX 32
#define ERR_PATH "/tmp/hepu-runapp.err"

static int file_exists(const char *p)
{
    struct stat st;
    return p && p[0] && stat(p, &st) == 0 && S_ISREG(st.st_mode);
}

static int dir_exists(const char *p)
{
    struct stat st;
    return p && p[0] && stat(p, &st) == 0 && S_ISDIR(st.st_mode);
}

/* Provider checks: library/runtime packages live under /usr and are not copied
 * into each app. Unknown tokens may be provided by a marker file in
 * <HEPU_RUNTIME_MARKER_DIR|/usr/share/hepu/runtime>/<token>. */
static int token_available(const char *tok)
{
    if (!strcmp(tok, "runtime-x11")) {
        const char *xb = getenv("HEPU_XORG_BIN");
        if (!xb || !xb[0]) xb = "/usr/lib/xorg/Xorg";
        const char *xc = getenv("HEPU_XORG_CONF");
        if (!xc || !xc[0]) xc = "/etc/X11/xorg.conf";
        return file_exists(xb) && file_exists(xc);
    }
    if (!strcmp(tok, "runtime-32")) {
        return file_exists("/usr/lib/i386-linux-gnu/libc.so.6") ||
               file_exists("/lib/i386-linux-gnu/libc.so.6") ||
               file_exists("/lib/ld-linux.so.2");
    }
    if (!strcmp(tok, "runtime-gl-llvmpipe")) {
        return file_exists("/usr/lib/x86_64-linux-gnu/libGL.so.1") ||
               file_exists("/usr/lib/libGL.so.1");
    }
    if (strchr(tok, '/') || strstr(tok, "..")) return 0;
    char dir[512], path[768];
    const char *md = getenv("HEPU_RUNTIME_MARKER_DIR");
    if (!md || !md[0]) md = "/usr/share/hepu/runtime";
    snprintf(dir, sizeof(dir), "%s", md);
    snprintf(path, sizeof(path), "%s/%s", dir, tok);
    return file_exists(path);
}

static void write_err(const char *msg)
{
    /* Fresh 256MB default images may not have /tmp yet; create it so the
     * desktop can display the error banner instead of losing the message. */
    mkdir("/tmp", 01777);
    FILE *f = fopen(ERR_PATH, "w");
    if (f) { fputs(msg, f); fputc('\n', f); fclose(f); }
}

static void fail_msg(const char *msg)
{
    printf("HEPU-RUNAPP: %s\n", msg);
    fflush(stdout);
    write_err(msg);
}

static char *trim(char *s)
{
    size_t n = strlen(s);
    while (n && (s[n - 1] == '\n' || s[n - 1] == '\r')) s[--n] = 0;
    return s;
}

int main(int argc, char **argv)
{
    const char *mode = "launch";
    const char *app_id = NULL;
    if (argc == 3 && !strcmp(argv[1], "--check")) {
        mode = "check";
        app_id = argv[2];
    } else if (argc == 2) {
        app_id = argv[1];
    } else {
        printf("usage: hepu-runapp <app_id> | hepu-runapp --check <app_id>\n");
        return 2;
    }
    if (!app_id[0] || strlen(app_id) > 128) {
        fail_msg("invalid app_id");
        return 2;
    }

    const char *data_root = getenv("HEPKG_DATA_ROOT");
    if (!data_root || !data_root[0]) data_root = "/data";
    const char *cfg_root = getenv("HEPKG_CFG_ROOT");
    if (!cfg_root || !cfg_root[0]) cfg_root = "/cfg";

    char reg_path[768];
    snprintf(reg_path, sizeof(reg_path), "%s/apps/registry.tsv", data_root);
    FILE *rf = fopen(reg_path, "r");
    if (!rf) {
        char m[256];
        snprintf(m, sizeof(m), "registry not found: %s", reg_path);
        fail_msg(m);
        return 3;
    }
    static char line[8192];
    int found = 0;
    char app_name[256] = "", category[64] = "", runtime[64] = "", session[64] = "";
    char entry[1024] = "", icon[1024] = "", minmem[32] = "", requires[1024] = "";
    while (fgets(line, sizeof(line), rf)) {
        size_t len = strlen(line);
        if (len == sizeof(line) - 1 && line[len - 1] != '\n') {
            int c; while ((c = fgetc(rf)) != EOF && c != '\n') {}
        }
        trim(line);
        if (!line[0] || line[0] == '#') continue;
        char *fields[9] = {0};
        char *p = line;
        for (int i = 0; i < 9; i++) {
            fields[i] = p;
            char *tab = strchr(p, '\t');
            if (i < 8) {
                if (!tab) { if (i >= 8) break; else break; }
                *tab = 0; p = tab + 1;
            }
        }
        if (strcmp(fields[0], app_id) != 0) continue;
        snprintf(app_name, sizeof(app_name), "%s", fields[1] ? fields[1] : "");
        snprintf(category, sizeof(category), "%s", fields[2] ? fields[2] : "");
        snprintf(runtime, sizeof(runtime), "%s", fields[3] ? fields[3] : "");
        snprintf(session, sizeof(session), "%s", fields[4] ? fields[4] : "");
        snprintf(entry, sizeof(entry), "%s", fields[5] ? fields[5] : "");
        snprintf(icon, sizeof(icon), "%s", fields[6] ? fields[6] : "");
        snprintf(minmem, sizeof(minmem), "%s", fields[7] ? fields[7] : "");
        snprintf(requires, sizeof(requires), "%s", fields[8] ? fields[8] : "");
        found = 1;
        break;
    }
    fclose(rf);
    (void)app_name; (void)category; (void)icon; (void)minmem;
    if (!found) {
        char m[256]; snprintf(m, sizeof(m), "app not installed: %s", app_id);
        fail_msg(m);
        return 4;
    }

    char app_dir[768], want_prefix[768];
    snprintf(app_dir, sizeof(app_dir), "%s/apps/%s", data_root, app_id);
    snprintf(want_prefix, sizeof(want_prefix), "%s/", app_dir);
    if (strncmp(entry, want_prefix, strlen(want_prefix)) != 0 || strstr(entry, "..")) {
        char m[256]; snprintf(m, sizeof(m), "registry entry outside app dir: %s", entry);
        fail_msg(m);
        return 5;
    }
    if (!dir_exists(app_dir)) {
        char m[256]; snprintf(m, sizeof(m), "app directory missing: %s", app_dir);
        fail_msg(m);
        return 5;
    }
    if (!file_exists(entry)) {
        char m[512]; snprintf(m, sizeof(m), "entry missing: %s", entry);
        fail_msg(m);
        return 5;
    }
    if (access(entry, X_OK) != 0) {
        char m[512]; snprintf(m, sizeof(m), "entry not executable: %s", entry);
        fail_msg(m);
        return 5;
    }
    if (!runtime[0] || (strcmp(runtime, "native64") && strcmp(runtime, "linux64") &&
                        strcmp(runtime, "linux32") && strcmp(runtime, "session-x11"))) {
        char m[256]; snprintf(m, sizeof(m), "unsupported runtime: %s", runtime[0] ? runtime : "(empty)");
        fail_msg(m);
        return 6;
    }
    if (!session[0] || (strcmp(session, "none") && strcmp(session, "display") &&
                        strcmp(session, "x11") && strcmp(session, "fbdev"))) {
        char m[256]; snprintf(m, sizeof(m), "unsupported session: %s", session[0] ? session : "(empty)");
        fail_msg(m);
        return 6;
    }

    /* Requires check (missing token names are reported explicitly). */
    char missing[512] = "";
    if (requires[0]) {
        char req_copy[1024];
        snprintf(req_copy, sizeof(req_copy), "%s", requires);
        char *save = NULL;
        for (char *tok = strtok_r(req_copy, ",", &save); tok; tok = strtok_r(NULL, ",", &save)) {
            if (!tok[0]) continue;
            if (!token_available(tok)) {
                if (missing[0]) strncat(missing, ",", sizeof(missing) - strlen(missing) - 1);
                strncat(missing, tok, sizeof(missing) - strlen(missing) - 1);
            }
        }
    }
    if (missing[0]) {
        char m[768];
        snprintf(m, sizeof(m), "missing required runtime: %s (app=%s)", missing, app_id);
        if (!strcmp(mode, "check")) {
            printf("HEPU-RUNAPP CHECK MISSING app=%s requires=%s missing=%s\n", app_id, requires, missing);
            return 127;
        }
        fail_msg(m);
        return 127;
    }
    if (!strcmp(mode, "check")) {
        printf("HEPU-RUNAPP CHECK OK app=%s runtime=%s session=%s requires=%s\n",
               app_id, runtime, session, requires[0] ? requires : "(none)");
        return 0;
    }

    unlink(ERR_PATH);
    int is_x11 = !strcmp(runtime, "session-x11") || !strcmp(session, "x11");
    if (is_x11) {
        /* D2a boundary: generic X11 handoff needs the ring3 desktop to pause
         * FB/input and Xorg to own /dev/fb0; until that contract lands, point
         * to the still-missing generic session script instead of failing silently. */
        const char *x11s = getenv("HEPU_X11_SESSION_SH");
        if (!x11s || !x11s[0]) x11s = "/usr/bin/hepu-x11-session.sh";
        if (!file_exists(x11s)) {
            char m[768];
            snprintf(m, sizeof(m), "session-x11 not available yet: %s missing (app=%s)", x11s, app_id);
            fail_msg(m);
            return 126;
        }
        printf("HEPU-RUNAPP: launch app=%s runtime=%s session=%s via %s\n",
               app_id, runtime, session, x11s);
        fflush(stdout);
        char *av[6];
        av[0] = "/bin/dash"; av[1] = (char *)x11s; av[2] = (char *)app_id;
        av[3] = app_dir; av[4] = entry; av[5] = NULL;
        execv("/bin/dash", av);
        char m[512]; snprintf(m, sizeof(m), "exec dash failed for %s: %s", x11s, strerror(errno));
        fail_msg(m);
        return 126;
    }

    if (chdir(app_dir) != 0) {
        char m[768]; snprintf(m, sizeof(m), "chdir %s failed: %s", app_dir, strerror(errno));
        fail_msg(m);
        return 7;
    }

    /* Runtime environment for Linux-binary packages. native64 packages run
     * without extra env (ulib contract); still get PATH/HOME for consistency. */
    char home[768];
    snprintf(home, sizeof(home), "%s/%s", cfg_root, app_id);
    if (!dir_exists(home)) {
        mkdir(cfg_root, 0755);
        mkdir(home, 0755);
    }
    if (!dir_exists(home)) snprintf(home, sizeof(home), "/tmp");
    setenv("HOME", home, 1);
    setenv("PATH", "/bin:/usr/bin", 1);
    if (!strcmp(runtime, "linux64") || !strcmp(runtime, "linux32")) {
        char ldpath[2048];
        snprintf(ldpath, sizeof(ldpath),
                 "%s/lib:%s/lib64:/usr/lib/x86_64-linux-gnu:/lib/x86_64-linux-gnu:"
                 "/usr/lib/i386-linux-gnu:/lib/i386-linux-gnu:/usr/lib:/lib",
                 app_dir, app_dir);
        setenv("LD_LIBRARY_PATH", ldpath, 1);
        setenv("XDG_CONFIG_HOME", home, 1);
    }

    printf("HEPU-RUNAPP: launch app=%s runtime=%s session=%s entry=%s\n",
           app_id, runtime, session, entry);
    fflush(stdout);
    char *av[2];
    av[0] = entry;
    av[1] = NULL;
    execv(entry, av);
    char m[768];
    snprintf(m, sizeof(m), "exec %s failed: %s", entry, strerror(errno));
    fail_msg(m);
    return 126;
}
