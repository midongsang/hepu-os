/* ============================================================================
 * 赫普OS - 系统服务管理器 (systemd式)
 * 服务注册/启动/停止/依赖/监控/自动重启
 *
 * 第二阶段（2026-11-26）：依赖拓扑顺序、健康检查、失败指数退避、
 * 空壳(STUB)显式标注。统一表是 32/64 唯一服务生命周期事实源。
 * ========================================================================== */

#include <stdint.h>
#include "services.h"
#include "vga.h"
#include "string.h"
#include "pit.h"
#include "crash_ctx.h"
#include "event_log.h"

#ifdef HEPU_KERNEL_64
/* 64 位当前没有 32 位 crash_ctx 的 restart snapshot 实现；
 * 服务管理只记录失败事件，不伪造恢复现场。 */
void crash_ctx_snapshot_for_restart(uint32_t pid)
{
    (void)pid;
}
#endif

/* ---------------------------------------------------------------------------
 * 事件码（本模块局部常量；event_log.h 归另一路维护，不在此处改公共头）
 * 10=registered 11=started 12=stopping 13=start failed（第一阶段沿用）
 * 14=backoff scheduled（新：已安排退避重试）
 * 15=give up（新：超过重试上限，停止重试）
 * 16=dependency error（新：缺依赖 / 循环依赖）
 * ------------------------------------------------------------------------- */
#define SVC_EV_REGISTERED    10
#define SVC_EV_STARTED       11
#define SVC_EV_STOPPING      12
#define SVC_EV_START_FAILED  13
#define SVC_EV_BACKOFF       14
#define SVC_EV_GIVEUP        15
#define SVC_EV_DEP_ERROR     16
#define SVC_EV_LIVENESS_LOST 17

#define SVC_MAX_RETRIES_DEFAULT 3
#define SVC_BACKOFF_BASE_TICKS  1   /* 退避基数：1/2/4/8 tick 指数递增 */
#define SVC_BACKOFF_MAX_SHIFT    3

static service_t services[SERVICE_MAX];
/* 注册时的默认启动策略。用并行数组而不是扩 service_t：
 * service_t 布局被 shell/状态拷贝依赖，扩结构会踩栈上 32 项快照。 */
static service_start_t service_default_policy[SERVICE_MAX];
static int service_count = 0;
static int services_initialized = 0;

/* OPEN-SVC-DESC-01：服务描述写入必须受 SERVICE_DESC_LEN 约束，禁止无界 strcpy；
 * 超长内容截断并始终保留 NUL，避免覆盖 service_def_t 相邻函数指针字段。 */
_Static_assert(sizeof(((service_def_t *)0)->description) == SERVICE_DESC_LEN,
               "service_def_t.description size mismatch");
static void svc_copy_description(char *dst, size_t cap, const char *src)
{
    if (!dst || cap == 0) return;
    size_t n = src ? strlen(src) : 0;
    if (n >= cap) n = cap - 1;
    if (n) memcpy(dst, src, n);
    dst[n] = '\0';
}

/* 测试钩子：替换单调 tick 来源；0 表示用平台默认时钟。 */
static uint64_t (*svc_clock_hook)(void) = 0;

/* OPEN-06 验收探针开关：默认不注册。仅当启动参数带 hepu.svcprobe=1
 * （32 位 multiboot cmdline / 64 位 UEFI cmdline），或构建显式打开
 * HEPU_SVC_PROBE 宏时才注册。探针是测试夹具，不是产品服务。 */
static int svc_probe_enabled(void)
{
#ifdef HEPU_SVC_PROBE
    return 1;
#else
#ifdef HEPU_KERNEL_64
    extern int bootopts_svcprobe(void);
    return bootopts_svcprobe();
#else
    extern int multiboot_has_param(const char *key);
    return multiboot_has_param("hepu.svcprobe=1");
#endif
#endif
}

void services_set_clock_hook(uint64_t (*fn)(void))
{
    svc_clock_hook = fn;
}

static uint64_t svc_now_ticks(void)
{
    if (svc_clock_hook) return svc_clock_hook();
#ifdef HEPU_KERNEL_64
    extern uint64_t pit64_get_ticks(void);
    return pit64_get_ticks();
#else
    return (uint64_t)pit_get_ticks();
#endif
}

void services_init(void)
{
    for (int i = 0; i < SERVICE_MAX; i++) {
        services[i].used = 0;
    }
    service_count = 0;
    services_initialized = 1;
    svc_clock_hook = 0;
    vga_puts("[SERVICES] service manager init done \n");
}

int services_register(service_def_t *def)
{
    if (!def || !services_initialized) return -1;

    /* 检查是否已注册 */
    for (int i = 0; i < SERVICE_MAX; i++) {
        if (services[i].used && strcmp(services[i].def.name, def->name) == 0) {
            return -1;
        }
    }

    for (int i = 0; i < SERVICE_MAX; i++) {
        if (!services[i].used) {
            memset(&services[i], 0, sizeof(service_t));
            services[i].used = 1;
            memcpy(&services[i].def, def, sizeof(service_def_t));
            /* 边界兜底：外部调用方若传入未终止字符串，入库前强制补 NUL。 */
            services[i].def.name[SERVICE_NAME_LEN - 1] = '\0';
            services[i].def.description[SERVICE_DESC_LEN - 1] = '\0';
            service_default_policy[i] = def->start_policy;
            services[i].state = SERVICE_INACTIVE;
            services[i].health = def->stub ? HEALTH_STUB : HEALTH_UNKNOWN;
            service_count++;
            vga_printf("[SERVICES] registered: %s%s\n", def->name,
                       def->stub ? " (stub)" : "");
            event_log_emit(EVENT_INFO, "service", SVC_EV_REGISTERED,
                           "registered %s%s", def->name,
                           def->stub ? " (stub)" : "");
            return 0;
        }
    }
    return -1;
}

static service_t *find_service(const char *name)
{
    if (!name) return NULL;
    for (int i = 0; i < SERVICE_MAX; i++) {
        if (services[i].used && strcmp(services[i].def.name, name) == 0) {
            return &services[i];
        }
    }
    return NULL;
}

static int svc_index_of(const char *name)
{
    for (int i = 0; i < SERVICE_MAX; i++) {
        if (services[i].used && strcmp(services[i].def.name, name) == 0) {
            return i;
        }
    }
    return -1;
}

static int svc_max_retries(const service_t *svc)
{
    return svc->def.max_retries > 0 ? svc->def.max_retries : SVC_MAX_RETRIES_DEFAULT;
}

/* 检查依赖是否都已注册；返回第一个缺失依赖名（out 参数），无缺失返回 0。 */
static int svc_first_missing_dep(const service_t *svc, char *missing, int miss_len)
{
    for (int i = 0; i < svc->def.dep_count; i++) {
        if (svc_index_of(svc->def.depends[i]) < 0) {
            if (missing) strncpy(missing, svc->def.depends[i], miss_len - 1);
            missing[miss_len - 1] = 0;
            return -1;
        }
    }
    return 0;
}

/* 检测到的回边两端（环上服务），供启动路径剔除。 */
static int cycle_a = -1;
static int cycle_b = -1;

/* DFS 循环依赖检测：color 0=白 1=灰 2=黑。回边即环。 */
static int svc_dfs_cycle(int idx, int *color)
{
    color[idx] = 1;
    for (int d = 0; d < services[idx].def.dep_count; d++) {
        int j = svc_index_of(services[idx].def.depends[d]);
        if (j < 0) continue; /* 缺依赖由缺依赖路径单独报错 */
        if (color[j] == 1) {
            cycle_a = idx;
            cycle_b = j;
            vga_printf("[SERVICES] dependency cycle: %s <-> %s\n",
                       services[idx].def.name, services[j].def.name);
            event_log_emit(EVENT_ERROR, "service", SVC_EV_DEP_ERROR,
                           "cycle: %s depends on %s",
                           services[idx].def.name, services[j].def.name);
            return -1;
        }
        if (color[j] == 0 && svc_dfs_cycle(j, color) != 0) return -1;
    }
    color[idx] = 2;
    return 0;
}

static int svc_has_cycle(void)
{
    int color[SERVICE_MAX];
    cycle_a = -1;
    cycle_b = -1;
    for (int i = 0; i < SERVICE_MAX; i++) color[i] = 0;
    for (int i = 0; i < SERVICE_MAX; i++) {
        if (services[i].used && color[i] == 0) {
            if (svc_dfs_cycle(i, color) != 0) return -1;
        }
    }
    return 0;
}

/* Kahn 拓扑排序；返回可排序服务个数，order 内为服务表下标。 */
static int svc_topo_order(int *order, int max_out)
{
    int indeg[SERVICE_MAX];
    int queue[SERVICE_MAX];
    int head = 0, tail = 0, count = 0;

    for (int i = 0; i < SERVICE_MAX; i++) {
        indeg[i] = 0;
        if (!services[i].used) continue;
        for (int d = 0; d < services[i].def.dep_count; d++) {
            if (svc_index_of(services[i].def.depends[d]) >= 0) indeg[i]++;
        }
    }
    for (int i = 0; i < SERVICE_MAX; i++) {
        if (services[i].used && indeg[i] == 0) queue[tail++] = i;
    }
    while (head < tail) {
        int u = queue[head++];
        if (count < max_out) order[count++] = u;
        for (int v = 0; v < SERVICE_MAX; v++) {
            if (!services[v].used) continue;
            int depends_u = 0;
            for (int d = 0; d < services[v].def.dep_count; d++) {
                if (strcmp(services[v].def.depends[d], services[u].def.name) == 0) {
                    depends_u = 1; break;
                }
            }
            if (depends_u && --indeg[v] == 0) queue[tail++] = v;
        }
    }
    return count;
}

/* boot 自动启动时，依赖被 disable 的服务不再拉起。
 * 手动 service start 也会被 services_start 的 disabled 守卫拦住；
 * 要恢复启动，先 service enable。 */
static int svc_all_deps_enabled(service_t *svc)
{
    for (int i = 0; i < svc->def.dep_count; i++) {
        service_t *dep = find_service(svc->def.depends[i]);
        if (dep && !dep->def.enabled) return 0;
    }
    return 1;
}

int services_start(const char *name)
{
    service_t *svc = find_service(name);
    if (!svc) {
        vga_printf("[SERVICES] error: service '%s' not found \n", name);
        return -1;
    }
    if (svc->state == SERVICE_ACTIVE || svc->state == SERVICE_ACTIVATING) {
        return 0;
    }
    /* disable 是跨重启的硬开关：依赖递归/manual start 都不能绕开。
     * 要恢复启动，先 service enable。 */
    if (!svc->def.enabled) {
        vga_printf("[SERVICES] start refused: %s disabled\n", name);
        return -1;
    }

    /* 依赖必须已注册：缺依赖明确报错并记事件，不静默跳过。 */
    char missing[SERVICE_NAME_LEN];
    if (svc_first_missing_dep(svc, missing, sizeof(missing)) != 0) {
        vga_printf("[SERVICES] dep missing: %s needs %s\n", name, missing);
        event_log_emit(EVENT_ERROR, "service", SVC_EV_DEP_ERROR,
                       "dep missing: %s needs %s", name, missing);
        svc->state = SERVICE_FAILED;
        svc->health = HEALTH_FAILED;
        return -1;
    }

    /* 依赖未激活则先递归启动；仍不满足则报错。 */
    for (int i = 0; i < svc->def.dep_count; i++) {
        services_start(svc->def.depends[i]);
    }
    for (int i = 0; i < svc->def.dep_count; i++) {
        service_t *dep = find_service(svc->def.depends[i]);
        if (!dep || dep->state != SERVICE_ACTIVE) {
            vga_printf("[SERVICES] dependency unsatisfied: %s needs %s\n",
                       name, svc->def.depends[i]);
            event_log_emit(EVENT_ERROR, "service", SVC_EV_DEP_ERROR,
                           "dep unsatisfied: %s needs %s",
                           name, svc->def.depends[i]);
            svc->state = SERVICE_FAILED;
            svc->health = HEALTH_FAILED;
            return -1;
        }
    }

    svc->state = SERVICE_ACTIVATING;
    vga_printf("[SERVICES] start: %s\n", name);

    if (svc->def.start_func) {
        int ret = svc->def.start_func();
        if (ret != 0) {
            svc->state = SERVICE_FAILED;
            svc->health = HEALTH_FAILED;
            svc->exit_code = ret;
            svc->fail_count++;
            vga_printf("[SERVICES] start failed: %s(code=%d)\n", name, ret);
            event_log_emit(EVENT_ERROR, "service", SVC_EV_START_FAILED,
                           "start failed %s rc=%d", name, ret);

            int maxr = svc_max_retries(svc);
            if (svc->def.restart_on_failure && svc->retry_attempt < maxr) {
                crash_ctx_snapshot_for_restart((uint32_t)svc->def.pid);
                int shift = svc->retry_attempt < SVC_BACKOFF_MAX_SHIFT
                            ? svc->retry_attempt : SVC_BACKOFF_MAX_SHIFT;
                uint32_t delay = SVC_BACKOFF_BASE_TICKS << shift;
                svc->backoff_until = (uint32_t)svc_now_ticks() + delay;
                vga_printf("[SERVICES] backoff: retry %d/%d %s in %d ticks\n",
                           svc->retry_attempt + 1, maxr, name, delay);
                event_log_emit(EVENT_WARN, "service", SVC_EV_BACKOFF,
                               "backoff retry %d/%d %s delay=%d ticks",
                               svc->retry_attempt + 1, maxr, name, delay);
            } else {
                svc->backoff_until = 0;
                vga_printf("[SERVICES] give up: %s after %d failures\n",
                           name, svc->fail_count);
                event_log_emit(EVENT_ERROR, "service", SVC_EV_GIVEUP,
                               "give up %s after %d failures",
                               name, svc->fail_count);
            }
            return -1;
        }
    }

    svc->state = SERVICE_ACTIVE;
    svc->start_time = svc_now_ticks();
    svc->fail_count = 0;
    svc->retry_attempt = 0;
    svc->restart_count = 0;
    svc->backoff_until = 0;
    /* 空壳服务保持 STUB：start_func 返回成功只代表状态机接受请求，
     * 不代表真实 daemon/进程已拉起，不得报 HEALTHY。 */
    if (svc->def.stub) {
        svc->health = HEALTH_STUB;
    } else if (svc->def.start_func) {
        svc->health = HEALTH_HEALTHY;
    } else {
        svc->health = HEALTH_UNKNOWN;
    }
    vga_printf("[SERVICES] started: %s (%s)\n", name,
               svc->health == HEALTH_STUB ? "stub" :
               svc->health == HEALTH_HEALTHY ? "healthy" : "unknown");
    event_log_emit(EVENT_INFO, "service", SVC_EV_STARTED, "started %s%s",
                   name, svc->def.stub ? " (stub)" : "");
    return 0;
}

int services_stop(const char *name)
{
    service_t *svc = find_service(name);
    if (!svc) return -1;
    if (svc->state != SERVICE_ACTIVE) return 0;

    svc->state = SERVICE_DEACTIVATING;
    vga_printf("[SERVICES] stop: %s\n", name);
    event_log_emit(EVENT_INFO, "service", SVC_EV_STOPPING, "stopping %s", name);

    if (svc->def.stop_func) {
        int rc = svc->def.stop_func();
        if (rc != 0) {
            svc->state = SERVICE_FAILED;
            svc->health = HEALTH_FAILED;
            svc->exit_code = rc;
            vga_printf("[SERVICES] stop failed: %s (rc=%d)\n", name, rc);
            event_log_emit(EVENT_ERROR, "service", SVC_EV_STOPPING,
                           "stop failed %s rc=%d", name, rc);
            return rc;
        }
    }

    svc->state = SERVICE_INACTIVE;
    svc->stop_time = svc_now_ticks();
    svc->health = svc->def.stub ? HEALTH_STUB : HEALTH_UNKNOWN;
    svc->def.pid = 0;
    svc->backoff_until = 0;
    return 0;
}

int services_restart(const char *name)
{
    int ret = services_stop(name);
    if (ret != 0) return ret;
    return services_start(name);
}

int services_reload(const char *name)
{
    service_t *svc = find_service(name);
    if (!svc || svc->state != SERVICE_ACTIVE) return -1;
    vga_printf("[SERVICES] re- load: %s\n", name);
    return 0;
}

int services_status(const char *name, service_t *status)
{
    service_t *svc = find_service(name);
    if (!svc || !status) return -1;
    memcpy(status, svc, sizeof(service_t));
    return 0;
}

int services_list(service_t *list, int max)
{
    if (!list) return 0;
    int count = 0;
    for (int i = 0; i < SERVICE_MAX && count < max; i++) {
        if (services[i].used) {
            memcpy(&list[count], &services[i], sizeof(service_t));
            count++;
        }
    }
    return count;
}

int services_enable(const char *name)
{
    service_t *svc = find_service(name);
    if (!svc) return -1;
    svc->def.enabled = 1;
    svc->def.start_policy = service_default_policy[svc - services];
    (void)services_save_config();
    return 0;
}

static int svc_depends_on_disabled(service_t *svc, int depth);

int services_disable(const char *name)
{
    service_t *svc = find_service(name);
    if (!svc) return -1;
    svc->def.enabled = 0;
    svc->def.start_policy = SERVICE_START_MANUAL;
    (void)services_save_config();

    /* disable 不能只改持久化字段：当前 boot 已经 active 的实例也要停掉，
     * 否则 service list 会出现 enabled=0 但 active 的矛盾状态。
     * 先按逆序停依赖者（目标已置 enabled=0，svc_depends_on_disabled 可递归
     * 识别间接依赖），最后再停目标自身；返回任一 stop 失败。 */
    int stop_rc = 0;
    for (int i = SERVICE_MAX - 1; i >= 0; i--) {
        service_t *s = &services[i];
        if (!s->used || s->state != SERVICE_ACTIVE) continue;
        if (s == svc) continue;
        if (!svc_depends_on_disabled(s, 0)) continue;
        int rc = services_stop(s->def.name);
        vga_printf("[SERVICES] disable stop: %s rc=%d\n", s->def.name, rc);
        if (rc != 0) stop_rc = rc;
    }
    if (svc->state == SERVICE_ACTIVE) {
        int rc = services_stop(name);
        vga_printf("[SERVICES] disable stop: %s rc=%d\n", name, rc);
        if (rc != 0) stop_rc = rc;
    }
    return stop_rc;
}

/* ============================================================================
 * /cfg/services.conf：启停策略持久化
 *
 * 格式（纯文本，一行一项）：
 *   # HepuOS service policy v1: <name> <enabled 0|1> <boot|late|demand|manual>
 *   residentd 0 late
 *
 * 设计边界：
 * - 只持久化 "是否启用 + 默认启动策略"，不持久化当前运行态。
 *   service stop/start 仍是本 boot 的运行时动作；enable/disable 才跨重启。
 * - 加载点在 /cfg 挂载之后、late boot 首次轮询之前。此时早启动的 BOOT
 *   服务已经跑过；加载后会把 disabled 服务及其依赖者停掉，保证当前 boot
 *   末态一致。由于 services_start_boot 仍早于本加载点，BOOT 服务每次启动
 *   会先按默认短暂启动一次，再由这里停掉；不是加载前就跳过。
 * - 文件缺失 = 使用注册默认；文件格式错误 = 整份拒绝并回退默认，不半套用。
 * - 写入先写 .tmp，再替换正式文件；掉电窗口内最多留下 tmp，正式文件缺失
 *   时下一 boot 回退默认，不会把半截配置当成有效配置。
 * ========================================================================== */
/* 服务是否直接或间接依赖一个被 disable 的服务。用于配置加载后
 * 把早 BOOT 阶段已经拉起的依赖者也停掉，避免 active 却缺依赖。 */
static int svc_depends_on_disabled(service_t *svc, int depth)
{
    if (depth > SERVICE_MAX) return 1;
    for (int i = 0; i < svc->def.dep_count; i++) {
        service_t *dep = find_service(svc->def.depends[i]);
        if (!dep) continue;
        if (!dep->def.enabled) return 1;
        if (svc_depends_on_disabled(dep, depth + 1)) return 1;
    }
    return 0;
}

#define SVC_CFG_PATH "/cfg/services.conf"
#define SVC_CFG_TMP  "/cfg/services.conf.tmp"
#define SVC_CFG_MAX  4096

#ifdef HEPU_KERNEL_64
extern int ext2_64_read_file(const char *path, uint8_t *buffer, uint32_t max_size);
extern int ext2_64_write_file(const char *path, const uint8_t *data, uint32_t size);
extern int ext2_64_delete_file(const char *path);
extern int ext2_64_rename(const char *oldpath, const char *newpath);

static const char *svc_policy_name(service_start_t policy)
{
    switch (policy) {
    case SERVICE_START_BOOT:      return "boot";
    case SERVICE_START_BOOT_LATE: return "late";
    case SERVICE_START_DEMAND:    return "demand";
    case SERVICE_START_MANUAL:    return "manual";
    default:                      return "manual";
    }
}

static int svc_policy_parse(const char *text, service_start_t *policy)
{
    if (strcmp(text, "boot") == 0)   { *policy = SERVICE_START_BOOT; return 0; }
    if (strcmp(text, "late") == 0)   { *policy = SERVICE_START_BOOT_LATE; return 0; }
    if (strcmp(text, "demand") == 0) { *policy = SERVICE_START_DEMAND; return 0; }
    if (strcmp(text, "manual") == 0) { *policy = SERVICE_START_MANUAL; return 0; }
    return -1;
}

static char *svc_cfg_trim(char *s)
{
    while (*s == ' ' || *s == '\t') s++;
    char *end = s + strlen(s);
    while (end > s && (end[-1] == ' ' || end[-1] == '\t' || end[-1] == '\r')) end--;
    *end = 0;
    return s;
}

/* 从一个已 trim 的行里取下一个空格分隔 token；会就地写 \0。 */
static char *svc_cfg_token(char **cursor)
{
    char *s = *cursor;
    while (*s == ' ' || *s == '\t') s++;
    if (!*s) { *cursor = s; return 0; }
    char *tok = s;
    while (*s && *s != ' ' && *s != '\t') s++;
    if (*s) *s++ = 0;
    *cursor = s;
    return tok;
}

static int svc_cfg_append(char *buf, int *len, const char *text)
{
    int n = (int)strlen(text);
    if (*len + n >= SVC_CFG_MAX) return -1;
    memcpy(buf + *len, text, n);
    *len += n;
    buf[*len] = 0;
    return 0;
}
#endif

int services_save_config(void)
{
#ifdef HEPU_KERNEL_64
    char buf[SVC_CFG_MAX];
    int len = 0;
    buf[0] = 0;
    const char *header =
        "# HepuOS service policy v1: <name> <enabled 0|1> <boot|late|demand|manual>\n";
    if (svc_cfg_append(buf, &len, header) != 0) return -1;

    for (int i = 0; i < SERVICE_MAX; i++) {
        if (!services[i].used) continue;
        service_start_t policy = services[i].def.enabled
            ? services[i].def.start_policy
            : service_default_policy[i];
        if (svc_cfg_append(buf, &len, services[i].def.name) != 0 ||
            svc_cfg_append(buf, &len, services[i].def.enabled ? " 1 " : " 0 ") != 0 ||
            svc_cfg_append(buf, &len, svc_policy_name(policy)) != 0 ||
            svc_cfg_append(buf, &len, "\n") != 0) {
            return -1;
        }
    }

    (void)ext2_64_delete_file(SVC_CFG_TMP);
    int w = ext2_64_write_file(SVC_CFG_TMP, (const uint8_t *)buf, (uint32_t)len);
    if (w <= 0) {
        vga_puts("[SERVICES] config save: write tmp failed\n");
        return -1;
    }

    /* 目标存在时 rename 会返回冲突；先删再换。掉电窗口内最多丢正式文件，
     * 下一 boot 走默认，不会读到半截内容。 */
    (void)ext2_64_delete_file(SVC_CFG_PATH);
    if (ext2_64_rename(SVC_CFG_TMP, SVC_CFG_PATH) != 0) {
        int w2 = ext2_64_write_file(SVC_CFG_PATH, (const uint8_t *)buf, (uint32_t)len);
        (void)ext2_64_delete_file(SVC_CFG_TMP);
        if (w2 <= 0) {
            vga_puts("[SERVICES] config save: rename/write final failed\n");
            return -1;
        }
    }
    vga_printf("[SERVICES] config saved: %d bytes\n", len);
    return 0;
#else
    /* 32 位主线尚未接 /cfg 持久化；启停只在本 boot 生效。 */
    return 0;
#endif
}

int services_load_config(void)
{
#ifdef HEPU_KERNEL_64
    uint8_t file[SVC_CFG_MAX];
    int n = ext2_64_read_file(SVC_CFG_PATH, file, sizeof(file) - 1);
    if (n <= 0) {
        vga_puts("[SERVICES] config: defaults (no /cfg/services.conf)\n");
        return 1;
    }
    if (n >= (int)sizeof(file) - 1) {
        vga_puts("[SERVICES] config invalid: too large, defaults kept\n");
        return -1;
    }
    file[n] = 0;

    typedef struct {
        int index;
        int enabled;
        service_start_t policy;
    } cfg_entry_t;
    cfg_entry_t entries[SERVICE_MAX];
    int entry_count = 0;
    int invalid = 0;

    char *p = (char *)file;
    while (*p) {
        char *line = p;
        while (*p && *p != '\n') p++;
        if (*p) *p++ = 0;
        line = svc_cfg_trim(line);
        if (!*line || *line == '#') continue;

        char *name = svc_cfg_token(&line);
        char *enabled_text = svc_cfg_token(&line);
        char *policy_text = svc_cfg_token(&line);
        char *extra = svc_cfg_token(&line);
        if (!name || !enabled_text || !policy_text || extra) {
            invalid = 1;
            break;
        }

        int enabled;
        if (strcmp(enabled_text, "1") == 0 || strcmp(enabled_text, "on") == 0) enabled = 1;
        else if (strcmp(enabled_text, "0") == 0 || strcmp(enabled_text, "off") == 0) enabled = 0;
        else { invalid = 1; break; }

        service_start_t policy;
        if (svc_policy_parse(policy_text, &policy) != 0) {
            invalid = 1;
            break;
        }

        service_t *svc = find_service(name);
        if (!svc) {
            /* 旧配置里可能有已删除的服务；忽略这一项，不阻断其余配置。 */
            vga_printf("[SERVICES] config: unknown service %s (ignored)\n", name);
            continue;
        }

        /* residentd 依赖 process64_init；不允许配置文件把它拉回早 BOOT。 */
        if (strcmp(svc->def.name, "residentd") == 0 &&
            policy == SERVICE_START_BOOT) {
            invalid = 1;
            break;
        }

        int idx = (int)(svc - services);
        int slot = -1;
        for (int k = 0; k < entry_count; k++) {
            if (entries[k].index == idx) { slot = k; break; }
        }
        if (slot < 0) {
            slot = entry_count++;
            entries[slot].index = idx;
        }
        entries[slot].enabled = enabled;
        entries[slot].policy = policy;
    }

    if (invalid) {
        vga_puts("[SERVICES] config invalid: syntax/policy error, defaults kept\n");
        return -1;
    }

    /* 先落持久化字段；早 BOOT 服务已在 services_start_boot 跑过，
     * 下面再按新 enabled 停掉 disabled 服务及依赖者。
     * late 服务会在 services_start_boot_late 的首轮按新 enabled 过滤。 */
    for (int k = 0; k < entry_count; k++) {
        service_t *svc = &services[entries[k].index];
        svc->def.enabled = entries[k].enabled;
        svc->def.start_policy = entries[k].policy;
    }

    /* 早 BOOT 服务在配置加载前已经启动；disable 要在本 boot 末态也生效，
     * 否则 service list 会看到 enabled=0 但 active 的矛盾状态。
     * 逆序停止（依赖者先停），与 services_stop_all 的顺序一致。 */
    for (int i = SERVICE_MAX - 1; i >= 0; i--) {
        if (!services[i].used || services[i].state != SERVICE_ACTIVE) continue;
        int must_stop = !services[i].def.enabled ||
                        svc_depends_on_disabled(&services[i], 0);
        if (!must_stop) continue;
        int rc = services_stop(services[i].def.name);
        vga_printf("[SERVICES] config stop: %s rc=%d\n",
                   services[i].def.name, rc);
    }

    vga_printf("[SERVICES] config loaded: %d entries\n", entry_count);
    return 0;
#else
    (void)0;
    return 0;
#endif
}

int services_is_active(const char *name)
{
    service_t *svc = find_service(name);
    if (!svc) return 0;
    return (svc->state == SERVICE_ACTIVE) ? 1 : 0;
}

int services_is_healthy(const char *name)
{
    service_t *svc = find_service(name);
    if (!svc) return 0;
    return (svc->health == HEALTH_HEALTHY) ? 1 : 0;
}

int services_wait(const char *name, int timeout_ms)
{
    (void)timeout_ms;
    service_t *svc = find_service(name);
    if (!svc) return -1;
    /* 原型阶段: 直接返回当前状态 */
    return (svc->state == SERVICE_ACTIVE) ? 0 : -1;
}

/* 内置服务启动函数（当前均为空壳：只打印状态机消息，未拉起真实 daemon/进程） */
static int svc_network_start(void)
{
    vga_puts("[SVC] net service start \n");
    return 0;
}
static int svc_network_stop(void) { return 0; }

/* network 服务在 services_start_boot 时网卡尚未初始化，只能是 STUB。
 * e1000/RTL8139 枚举完成后由 services_network_refresh() 决定是否升级：
 * 只有控制器真实在位才去掉 STUB，不把“初始化函数返回”当成网卡存在。 */
static int svc_network_status(void)
{
#ifdef HEPU_KERNEL_64
    extern int e1000_available(void);
    extern int rtl8139_available(void);
    return (e1000_available() || rtl8139_available()) ? 0 : -1;
#else
    return -1;
#endif
}

int services_network_refresh(void)
{
#ifdef HEPU_KERNEL_64
    extern int e1000_available(void);
    extern int rtl8139_available(void);
    service_t *svc = find_service("network");
    if (!svc) return -1;
    if (!e1000_available() && !rtl8139_available()) {
        vga_puts("[SERVICES] network backend absent, keep stub\n");
        return 0;
    }
    svc->def.stub = 0;
    svc->def.status_func = svc_network_status;
    svc_copy_description(svc->def.description, sizeof(svc->def.description),
                         "E1000/RTL8139 network backend (kernel device, no daemon)");
    if (svc->state == SERVICE_ACTIVE) svc->health = HEALTH_HEALTHY;
    vga_puts("[SERVICES] network backend ready (NIC)\n");
    event_log_emit(EVENT_INFO, "service", SVC_EV_STARTED,
                   "network backend ready (NIC)");
    return 1;
#else
    (void)0;
    return 0;
#endif
}

static int svc_gui_status(void)
{
#ifdef HEPU_KERNEL_64
    extern int desktop64_gui_ready(void);
    return desktop64_gui_ready() ? 0 : -1;
#else
    return -1;
#endif
}

/* gui 服务在 services_start_boot 时桌面尚未初始化，只能是 STUB。
 * 只有 desktop64_run() 真正进入事件循环后才调用本函数升级；文本模式
 * 或图形初始化失败不会调用，gui 保持 STUB。 */
int services_gui_refresh(void)
{
#ifdef HEPU_KERNEL_64
    extern int desktop64_gui_ready(void);
    service_t *svc = find_service("gui");
    if (!svc) return -1;
    if (!desktop64_gui_ready()) {
        vga_puts("[SERVICES] gui backend absent, keep stub\n");
        return 0;
    }
    svc->def.stub = 0;
    svc->def.status_func = svc_gui_status;
    svc_copy_description(svc->def.description, sizeof(svc->def.description),
                         "Hepu Desktop ring3 compositor (/bin/udesk64.elf)");
    if (svc->state == SERVICE_ACTIVE) {
        svc->health = HEALTH_HEALTHY;
        vga_puts("[SERVICES] gui active healthy\n");
    } else {
        vga_puts("[SERVICES] gui backend ready, service inactive\n");
    }
    event_log_emit(EVENT_INFO, "service", SVC_EV_STARTED,
                   "gui backend ready (desktop)");
    return 1;
#else
    (void)0;
    return 0;
#endif
}

static int svc_audio_start(void)
{
#ifdef HEPU_KERNEL_64
    /* 64 位音频后端桥接在 hsservices.c；统一表是唯一生命周期入口。 */
    extern int hs_audio_init(void);
    vga_puts("[SVC] audio service start (backend: hs_audio_init)\n");
    return hs_audio_init();
#else
    vga_puts("[SVC] audio service start \n");
    return 0;
#endif
}
static int svc_audio_stop(void) { return 0; }
static int svc_audio_status(void)
{
#ifdef HEPU_KERNEL_64
    extern int hs_audio_is_ready(void);
    return hs_audio_is_ready() ? 0 : -1;
#else
    return -1;
#endif
}

/* AC97 在 services_start_boot 之后才由 ac97_init() 枚举；启动时 audio 只能是
 * STUB。PCI/AC97 初始化完成后调用本函数：设备就绪才把 audio 升级为真实后端，
 * 不把“初始化函数返回 0”当成有设备。 */
int services_audio_refresh(void)
{
#ifdef HEPU_KERNEL_64
    extern int hs_audio_init(void);
    extern int hs_audio_is_ready(void);
    service_t *svc = find_service("audio");
    if (!svc) return -1;
    hs_audio_init();
    if (!hs_audio_is_ready()) {
        vga_puts("[SERVICES] audio backend absent, keep stub\n");
        return 0;
    }
    svc->def.stub = 0;
    svc->def.status_func = svc_audio_status;
    svc_copy_description(svc->def.description, sizeof(svc->def.description),
                         "AC97 audio backend (kernel device, no daemon)");
    if (svc->state == SERVICE_ACTIVE) svc->health = HEALTH_HEALTHY;
    vga_puts("[SERVICES] audio backend ready (AC97)\n");
    event_log_emit(EVENT_INFO, "service", SVC_EV_STARTED,
                   "audio backend ready (AC97)");
    return 1;
#else
    (void)0;
    return 0;
#endif
}

static int svc_bluetooth_start(void)
{
    vga_puts("[SVC] BT service start \n");
    return 0;
}
static int svc_bluetooth_stop(void) { return 0; }

static int svc_wifi_start(void)
{
    vga_puts("[SVC] WiFi service start \n");
    return 0;
}
static int svc_wifi_stop(void) { return 0; }

static int svc_gui_start(void)
{
    vga_puts("[SVC] GUI service start \n");
    return 0;
}
static int svc_gui_stop(void) { return 0; }

/* OPEN-06 验收探针夹具：前 3 次 start 确定性失败，第 4 次成功。
 * 仅用于在真实 boot 中观察 失败 → 退避排程 → 退避到期重试 → 成功(healthy)
 * 的监督链路；不是真实产品服务，不代表具备 daemon/进程拉起能力。 */
static int svc_probe_start_calls = 0;
static int svc_probe_start(void)
{
    svc_probe_start_calls++;
    if (svc_probe_start_calls <= 3) return -1;
    return 0;
}
static int svc_probe_stop(void) { return 0; }

/* OPEN-06：把已经存在的 kbeat 内核线程纳入服务生命周期。
 *
 * 这不是新起一个用户态 daemon，也不是把 STUB 伪装成 healthy：
 * - 线程本身由 kernel_main 在进程管理器初始化后创建（优先级 0，与 idle 轮转）；
 * - 本服务只登记其 pid，status_func 用进程槽存活判定；g_ksvc_beat 推进只作记录；
 * - 线程消失时只报 FAILED，不自动重建；显式 `service start heartbeat` 才尝试创建。
 * stop_func 不杀死 kbeat：该线程是内核基础心跳，不归服务管理器所有。 */
static int svc_heartbeat_pid = 0;
static uint64_t svc_heartbeat_last_beat = 0;

static int svc_heartbeat_start(void)
{
#ifdef HEPU_KERNEL_64
    extern volatile uint64_t g_ksvc_beat;
    extern int process64_create(const char *name, void (*entry)(void), int priority);
    extern void ksvc_beat_entry(void);
    extern void *process64_get_by_pid(int pid);

    if (svc_heartbeat_pid <= 0 || !process64_get_by_pid(svc_heartbeat_pid)) {
        svc_heartbeat_pid = process64_create("kbeat", ksvc_beat_entry, 0);
    }
    svc_heartbeat_last_beat = g_ksvc_beat;
    if (svc_heartbeat_pid <= 0) return -1;
    services_set_pid("heartbeat", svc_heartbeat_pid);
    return 0;
#else
    return -1;
#endif
}

static int svc_heartbeat_status(void)
{
#ifdef HEPU_KERNEL_64
    extern volatile uint64_t g_ksvc_beat;
    extern int process64_is_alive(int pid);

    if (svc_heartbeat_pid <= 0 || !process64_is_alive(svc_heartbeat_pid)) {
        return -1;
    }
    /* 进程存在即视为存活；g_ksvc_beat 只作为推进证据记录，不作为唯一判据。
     * 预桌面 shell 阶段 PIT 尚未驱动调度时，kbeat 可能长期 READY 而计数不涨，
     * 若以计数判死会造成服务反复误报。 */
    if (g_ksvc_beat != svc_heartbeat_last_beat) {
        svc_heartbeat_last_beat = g_ksvc_beat;
    }
    return 0;
#else
    return -1;
#endif
}

static int svc_heartbeat_stop(void)
{
    /* 心跳线程是内核基础线程，不由本服务终止；只停止监督。 */
    return 0;
}

int services_register_heartbeat(int pid)
{
    service_def_t def;
    memset(&def, 0, sizeof(def));
    strcpy(def.name, "heartbeat");
    svc_copy_description(def.description, sizeof(def.description),
                         " kernel kbeat thread (real thread, not stub)");
    def.type = SERVICE_TYPE_DAEMON;
    def.start_policy = SERVICE_START_MANUAL;
    def.start_func = svc_heartbeat_start;
    def.stop_func = svc_heartbeat_stop;
    def.status_func = svc_heartbeat_status;
    def.pid = pid;
    def.enabled = 1;
    /* 不在监控路径自动重建 kbeat：实测运行中 kill kbeat 会使后续 sleep 不再返回，
     * 调度器已依赖该心跳线程。存活丢失只报 FAILED，重建留给显式 service start。 */
    def.restart_on_failure = 0;
    def.max_retries = 0;
    def.stub = 0;
    svc_heartbeat_pid = pid;
    return services_register(&def);
}

/* OPEN-06：把 AP 上的常驻用户 ELF 纳入服务生命周期。
 * - start 只在 AP 调度就绪后创建 residentd 内核线程，由它 hepu_exec
 *   /bin/resident.elf；失败明确返回拒绝码。
 * - status 同时看内核线程槽和 g_resident_user_alive，用户 ELF 退出即 FAILED。
 * - stop 先跨核请求终止 AP 用户进程（由目标核用户态 IRQ 或 sys_sleep
 *   唤醒后的退出路径强制退出），再让内核线程自摘。
 * 这是第一个真实用户态 daemon 的最小闭环，仍不是通用 daemon 调度器。 */
static int svc_resident_stop(void);

static int svc_resident_start(void)
{
#ifdef HEPU_KERNEL_64
    extern int resident64_spawn(void);
    extern int user_process_pid_by_name(const char *path);
    extern int user_process_owner_cpu(int pid);
    extern uint64_t pit64_get_ms(void);
    extern int g_resident_thread_pid;
    extern int process64_is_alive(int pid);
    /* 启动超时后的退避重试不能在上一个 residentd 线程仍存活/仍在 exec 时
     * 再 spawn 一个：两个线程会在同一 AP 上并发 hepu_exec，破坏共享的用户
     * 返回现场。等旧线程真正退出后再重建。 */
    if (g_resident_thread_pid > 0 && process64_is_alive(g_resident_thread_pid))
        return -5;
    int pid = resident64_spawn();
    if (pid <= 0) return pid;
    services_set_pid("residentd", pid);
    /* 等到用户 ELF 已建槽并切到用户 CR3，避免 stop 撞上“线程已在 exec
     * 中但用户进程还没出现”的窗口。此时尚未执行用户第一条指令。 */
    uint64_t deadline = pit64_get_ms() + 1000;
    while (pit64_get_ms() < deadline) {
        int upid = user_process_pid_by_name("/bin/resident.elf");
        if (upid > 0 && user_process_owner_cpu(upid) >= 0) break;
        __asm__ volatile("pause");
    }
    int upid = user_process_pid_by_name("/bin/resident.elf");
    if (upid <= 0 || user_process_owner_cpu(upid) < 0) {
        svc_resident_stop();
        return -5;   /* user ELF did not enter user mode in time */
    }
    return 0;
#else
    return -1;
#endif
}

static int svc_resident_status(void)
{
#ifdef HEPU_KERNEL_64
    extern int g_resident_thread_pid;
    extern volatile int g_resident_user_alive;
    extern int process64_is_alive(int pid);
    extern int user_process_pid_by_name(const char *path);
    if (g_resident_thread_pid <= 0) return -1;
    if (!process64_is_alive(g_resident_thread_pid)) return -1;
    if (!g_resident_user_alive) return -1;
    if (user_process_pid_by_name("/bin/resident.elf") <= 0) return -1;
    return 0;
#else
    return -1;
#endif
}

static int svc_resident_stop(void)
{
#ifdef HEPU_KERNEL_64
    extern int user_process_pid_by_name(const char *path);
    extern int user_process_pid_active(int pid);
    extern int user_process_kill(int pid);
    extern int process64_is_alive(int pid);
    extern uint64_t pit64_get_ms(void);
    extern int g_resident_thread_pid;
    extern volatile int g_resident_user_alive;
    extern volatile int g_resident_exit_requested;

    int upid = user_process_pid_by_name("/bin/resident.elf");
    if (upid > 0) user_process_kill(upid);

    /* 给目标核最多 1500ms 的 IRQ 截获窗口。resident 每 1s sleep 一次，
     * 窗口必须跨过一轮睡眠；超时则返回失败，不伪造 stop 成功。
     * 这里按 pid 等 active 清零，不按名字：必须等槽位真正可复用，
     * 否则紧接着 start 会拿到 slot=1，用户栈/切换现场尚未收干净。 */
    uint64_t deadline = pit64_get_ms() + 1500;
    while (pit64_get_ms() < deadline && user_process_pid_active(upid)) {
        /* 不能在这里 process64_yield：shell 不是 process64 槽，让出后可能
         * 不再被调度回来。忙等只占 BSP，AP 仍能收 IRQ 完成强制退出。 */
        __asm__ volatile("pause");
    }
    g_resident_exit_requested = 1;
    uint64_t thread_deadline = pit64_get_ms() + 500;
    while (pit64_get_ms() < thread_deadline &&
           g_resident_thread_pid > 0 &&
           process64_is_alive(g_resident_thread_pid)) {
        __asm__ volatile("pause");
    }
    g_resident_user_alive = 0;
    if (user_process_pid_active(upid)) return -7;
    if (g_resident_thread_pid > 0 && process64_is_alive(g_resident_thread_pid))
        return -7;
    return 0;
#else
    return -1;
#endif
}

int services_register_resident(void)
{
    service_def_t def;
    memset(&def, 0, sizeof(def));
    strcpy(def.name, "residentd");
    svc_copy_description(def.description, sizeof(def.description),
                         " AP userland resident daemon (/data, log, boot-late)");
    def.type = SERVICE_TYPE_DAEMON;
    def.start_policy = SERVICE_START_BOOT_LATE;
    def.start_func = svc_resident_start;
    def.stop_func = svc_resident_stop;
    def.status_func = svc_resident_status;
    def.enabled = 1;
    /* 同 boot 重启已打通；用户 ELF 退出/崩溃后由 services_monitor 按
     * 默认 3 次退避重建。手动 stop 仍不触发自动恢复。 */
    def.restart_on_failure = 1;
    def.stub = 0;
    return services_register(&def);
}

int services_set_pid(const char *name, int pid)
{
    service_t *svc = find_service(name);
    if (!svc) return -1;
    svc->def.pid = pid;
    return 0;
}

/* 全图校验：缺依赖 / 循环依赖均记事件、置 FAILED 并返回 -1；
 * 供启动流程与 KUnit 复用。 */
int services_validate_graph(void)
{
    int err = 0;
    for (int i = 0; i < SERVICE_MAX; i++) {
        if (!services[i].used) continue;
        char missing[SERVICE_NAME_LEN];
        if (svc_first_missing_dep(&services[i], missing, sizeof(missing)) != 0) {
            vga_printf("[SERVICES] dep missing: %s needs %s\n",
                       services[i].def.name, missing);
            event_log_emit(EVENT_ERROR, "service", SVC_EV_DEP_ERROR,
                           "dep missing: %s needs %s",
                           services[i].def.name, missing);
            services[i].state = SERVICE_FAILED;
            services[i].health = HEALTH_FAILED;
            err = -1;
        }
    }
    if (svc_has_cycle() != 0) {
        for (int k = 0; k < 2; k++) {
            int i = (k == 0) ? cycle_a : cycle_b;
            if (i >= 0 && services[i].used) {
                services[i].state = SERVICE_FAILED;
                services[i].health = HEALTH_FAILED;
            }
        }
        err = -1;
    }
    return err;
}

int services_start_boot(void)
{
    vga_puts("[SERVICES] start boot service ...\n");

    /* 注册内置服务（全部 stub：无真实 daemon/进程，仅状态机） */
    service_def_t def;

    memset(&def, 0, sizeof(def));
    strcpy(def.name, "network");
    svc_copy_description(def.description, sizeof(def.description),
                         " net mgr service (stub: 无真实 daemon/进程)");
    def.type = SERVICE_TYPE_DAEMON;
    def.start_policy = SERVICE_START_BOOT;
    def.start_func = svc_network_start;
    def.stop_func = svc_network_stop;
    def.enabled = 1;
    def.stub = 1;
    services_register(&def);

    memset(&def, 0, sizeof(def));
    strcpy(def.name, "audio");
    svc_copy_description(def.description, sizeof(def.description),
                         " audio mgr service (stub: 无真实 daemon/进程)");
    def.type = SERVICE_TYPE_DAEMON;
    def.start_policy = SERVICE_START_BOOT;
    def.start_func = svc_audio_start;
    def.stop_func = svc_audio_stop;
    def.enabled = 1;
    def.stub = 1;
    services_register(&def);

    memset(&def, 0, sizeof(def));
    strcpy(def.name, "wifi");
    svc_copy_description(def.description, sizeof(def.description),
                         "WiFi mgr service (stub: 无真实 daemon/进程)");
    def.type = SERVICE_TYPE_DAEMON;
    def.start_policy = SERVICE_START_BOOT;
    def.start_func = svc_wifi_start;
    def.stop_func = svc_wifi_stop;
    def.dep_count = 1;
    strcpy(def.depends[0], "network");
    def.enabled = 1;
    def.stub = 1;
    services_register(&def);

    memset(&def, 0, sizeof(def));
    strcpy(def.name, "bluetooth");
    svc_copy_description(def.description, sizeof(def.description),
                         " BT mgr service (stub: 无真实 daemon/进程)");
    def.type = SERVICE_TYPE_DAEMON;
    def.start_policy = SERVICE_START_BOOT;
    def.start_func = svc_bluetooth_start;
    def.stop_func = svc_bluetooth_stop;
    def.dep_count = 1;
    strcpy(def.depends[0], "wifi");
    def.enabled = 1;
    def.stub = 1;
    services_register(&def);

    memset(&def, 0, sizeof(def));
    strcpy(def.name, "gui");
    svc_copy_description(def.description, sizeof(def.description),
                         " graphics 界面 service (stub: 无真实 daemon/进程)");
    def.type = SERVICE_TYPE_DAEMON;
    def.start_policy = SERVICE_START_BOOT;
    def.start_func = svc_gui_start;
    def.stop_func = svc_gui_stop;
    def.dep_count = 2;
    strcpy(def.depends[0], "network");
    strcpy(def.depends[1], "audio");
    def.enabled = 1;
    def.stub = 1;
    services_register(&def);

    /* OPEN-06：第一个真实用户态 daemon（手动启动，不抢开机启动路径）。 */
    services_register_resident();

    /* OPEN-06 验收探针：显式开关下才注册；明确标注为测试探针，
     * 不与内置五项 STUB 混在一起，也不伪造真实 daemon。 */
    if (svc_probe_enabled()) {
        memset(&def, 0, sizeof(def));
        strcpy(def.name, "svc-probe");
        svc_copy_description(def.description, sizeof(def.description),
                             " TEST PROBE (switch-gated): 3 starts fail, then healthy");
        def.type = SERVICE_TYPE_DAEMON;
        def.start_policy = SERVICE_START_BOOT;
        def.start_func = svc_probe_start;
        def.stop_func = svc_probe_stop;
        def.status_func = 0; /* 探针无状态检查函数，显式清零避免越界写污染 */
        def.enabled = 1;
        def.restart_on_failure = 1;
        def.max_retries = 3;
        def.stub = 0;
        services_register(&def);
    }

    /* 1) 全图校验：缺依赖 / 循环依赖明确报出并记事件，不静默跳过。 */
    int bad[SERVICE_MAX];
    for (int i = 0; i < SERVICE_MAX; i++) bad[i] = 0;
    services_validate_graph();

    /* 缺依赖服务置 FAILED 并剔除出启动序列。 */
    for (int i = 0; i < SERVICE_MAX; i++) {
        if (!services[i].used) continue;
        char missing[SERVICE_NAME_LEN];
        if (svc_first_missing_dep(&services[i], missing, sizeof(missing)) != 0) {
            services[i].state = SERVICE_FAILED;
            services[i].health = HEALTH_FAILED;
            bad[i] = 1;
        }
    }

    /* 2) 循环依赖：仅剔除回边两端的环上服务，其余照常排序启动。 */
    for (int k = 0; k < 2; k++) {
        int i = (k == 0) ? cycle_a : cycle_b;
        if (i >= 0 && services[i].used) {
            services[i].state = SERVICE_FAILED;
            services[i].health = HEALTH_FAILED;
            bad[i] = 1;
        }
    }

    /* 3) 拓扑顺序启动：依赖先于被依赖者。 */
    int order[SERVICE_MAX];
    int order_n = svc_topo_order(order, SERVICE_MAX);
    int started = 0;
    for (int k = 0; k < order_n; k++) {
        int i = order[k];
        if (bad[i]) continue;
        if (!services[i].def.enabled ||
            services[i].def.start_policy != SERVICE_START_BOOT) continue;
        if (!svc_all_deps_enabled(&services[i])) {
            vga_printf("[SERVICES] boot skip: %s dependency disabled\n",
                       services[i].def.name);
            continue;
        }
        if (services_start(services[i].def.name) == 0) started++;
    }

    vga_printf("[SERVICES] boot services started: %d/%d\n", started, service_count);
    return started;
}

int services_start_boot_late(void)
{
    static int done = 0;
    if (done) return 0;
    done = 1;
#ifndef HEPU_KERNEL_64
    vga_puts("[SERVICES] late boot skipped: 32-bit\n");
    return 0;
#else
    vga_puts("[SERVICES] start late boot service ...\n");
    /* residentd 要 AP；单核上保持 INACTIVE，让 manual start 继续返回 -3，
     * 而不是把不可用状态伪装成 FAILED。 */
    {
        extern uint32_t smp_get_cpu_count(void);
        if (smp_get_cpu_count() < 2) {
            vga_puts("[SERVICES] late boot skipped: single CPU\n");
            return 0;
        }
    }
#endif
    int order[SERVICE_MAX];
    int order_n = svc_topo_order(order, SERVICE_MAX);
    int started = 0;
    for (int k = 0; k < order_n; k++) {
        int i = order[k];
        if (!services[i].used || !services[i].def.enabled) continue;
        if (services[i].def.start_policy != SERVICE_START_BOOT_LATE) continue;
        if (services[i].state == SERVICE_ACTIVE) continue;
        if (services_start(services[i].def.name) == 0) started++;
    }
    vga_printf("[SERVICES] late boot services started: %d\n", started);
    return started;
}

int services_stop_all(void)
{
    int stopped = 0;
    /* 逆序停止 (先停依赖者) */
    for (int i = SERVICE_MAX - 1; i >= 0; i--) {
        if (services[i].used && services[i].state == SERVICE_ACTIVE) {
            if (services_stop(services[i].def.name) == 0) stopped++;
        }
    }
    return stopped;
}

void services_monitor_tick(void)
{
    uint64_t now = svc_now_ticks();

    /* OPEN-06：真实服务存活检测。只检查 ACTIVE、非 STUB 且提供 status_func
     * 的服务；探针/空壳不参与，避免把“状态机接受请求”当成 daemon 存活。 */
    for (int i = 0; i < SERVICE_MAX; i++) {
        service_t *svc = &services[i];
        if (!svc->used || svc->state != SERVICE_ACTIVE) continue;
        if (svc->def.stub || !svc->def.status_func) continue;
        if (svc->def.status_func() == 0) continue;

        svc->state = SERVICE_FAILED;
        svc->health = HEALTH_FAILED;
        svc->exit_code = -1;
        svc->fail_count++;
        vga_printf("[SERVICES] liveness lost: %s (fail=%d)\n",
                   svc->def.name, svc->fail_count);
        event_log_emit(EVENT_ERROR, "service", SVC_EV_LIVENESS_LOST,
                       "liveness lost %s fail=%d", svc->def.name, svc->fail_count);
        int maxr = svc_max_retries(svc);
        if (svc->def.restart_on_failure && svc->retry_attempt < maxr) {
            int shift = svc->retry_attempt < SVC_BACKOFF_MAX_SHIFT
                        ? svc->retry_attempt : SVC_BACKOFF_MAX_SHIFT;
            uint32_t delay = SVC_BACKOFF_BASE_TICKS << shift;
            svc->backoff_until = (uint32_t)svc_now_ticks() + delay;
            vga_printf("[SERVICES] backoff after liveness: retry %d/%d %s in %d ticks\n",
                       svc->retry_attempt + 1, maxr, svc->def.name, delay);
            event_log_emit(EVENT_WARN, "service", SVC_EV_BACKOFF,
                           "backoff after liveness %d/%d %s delay=%d ticks",
                           svc->retry_attempt + 1, maxr, svc->def.name, delay);
        } else {
            svc->backoff_until = 0;
            vga_printf("[SERVICES] give up: %s after %d failures\n",
                       svc->def.name, svc->fail_count);
            event_log_emit(EVENT_ERROR, "service", SVC_EV_GIVEUP,
                           "give up %s after %d failures",
                           svc->def.name, svc->fail_count);
        }
    }

    for (int i = 0; i < SERVICE_MAX; i++) {
        service_t *svc = &services[i];
        if (!svc->used || svc->state != SERVICE_FAILED) continue;
        if (!svc->def.restart_on_failure) continue;
        if (svc->backoff_until == 0) continue;                    /* 无待执行重试 / 已放弃 */
        if ((uint64_t)svc->backoff_until > now) continue;         /* 退避未到点 */
        svc->backoff_until = 0;
        svc->retry_attempt++;
        svc->restart_count = svc->retry_attempt;
        vga_printf("[SERVICES] retry after backoff: %s\n", svc->def.name);
        services_start(svc->def.name);
    }
}

/* 生产调度节流间隔：64 位 tick=1ms，32 位 PIT 100Hz（tick=10ms），
 * 两侧都收敛到约 250ms 一次，单次轮询只扫表，不构成可感知卡顿。 */
#ifdef HEPU_KERNEL_64
#define SVC_POLL_INTERVAL_TICKS 250u
#else
#define SVC_POLL_INTERVAL_TICKS 25u
#endif

void services_monitor_poll(void)
{
    static uint64_t last_poll = 0;
    uint64_t now = svc_now_ticks();
    if (now - last_poll < SVC_POLL_INTERVAL_TICKS) return;
    last_poll = now;
    /* late boot 服务依赖 AP/进程管理器，等 shell/桌面进入空闲轮询后再拉起，
     * 避免在 process64_init 刚返回、用户内存分配尚不可用的窗口里首启失败。 */
    services_start_boot_late();
#ifdef HEPU_KERNEL_64
    /* BSP 上没有定时器调度入口，孤儿僵尸在这里顺手回收；AP 由
     * process64_schedule() 入口回收。32 位没有 process64。 */
    { extern int process64_reap_orphans(void); (void)process64_reap_orphans(); }
#endif
    services_monitor_tick();
}

int services_count(void)
{
    return service_count;
}

int services_active_count(void)
{
    int count = 0;
    for (int i = 0; i < SERVICE_MAX; i++) {
        if (services[i].used && services[i].state == SERVICE_ACTIVE) count++;
    }
    return count;
}

int services_healthy_count(void)
{
    int count = 0;
    for (int i = 0; i < SERVICE_MAX; i++) {
        if (services[i].used && services[i].health == HEALTH_HEALTHY) count++;
    }
    return count;
}
