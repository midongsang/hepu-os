/* ============================================================================
 * OPEN-05: 32 位 logd 周期节拍
 *
 * 64 位桌面主循环每 6s 检查事件环并在有新 seq 时拉起 /bin/logd.elf。
 * 32 位没有可抢占的用户态桌面进程，不能常驻 logd；这里用 PIT 秒计数
 * 做同样的短命 worker 节拍：shell/键盘空闲路径每圈调用本函数，到点后
 * 同步 hepu_exec logd32.elf，worker 退出后控制权回到调用者。
 *
 * 只在 ext2 已挂载时运行；无盘启动不产生任何执行。节拍不是硬实时，
 * shell 卡在长命令里会暂停，和 64 位桌面主循环的口径一致。
 * ========================================================================== */
#include <stdint.h>
#include "pit.h"
#include "initrd.h"
#include "uproc.h"
#include "event_log.h"
#include "ide_ext2.h"
#include "vfs.h"
#include "kstdio.h"
#include <string.h>
#include <rtc.h>

#define LOGD32_PERIOD_SEC 6u

static uint32_t last_sec;
static int busy;

#ifdef HEPU_LOGD32_PROBE
/* 验收专用：跨午夜游标补扫夹具。写前一天日志（最大 seq=900）和当前游标 800，
 * 删掉当天日志；随后跑 logd32，验证当前日日志缺失时会补扫前一天并把游标抬到 900。 */
int logd32_crossday_probe(void)
{
    extern int ext2_mounted;
    extern void serial_puts(uint16_t, const char *);
    extern void serial_puthex(uint16_t, uint32_t);
    if (!ext2_mounted) {
        serial_puts(0x3F8, "[LOGD32-CROSS] skipped (no ext2)\n");
        return -1;
    }
    int h = 0, mi = 0, sec = 0, day = 0, mon = 0, yr = 0;
    if (rtc_get_time(&h, &mi, &sec, &day, &mon, &yr) != 0) {
        serial_puts(0x3F8, "[LOGD32-CROSS] rtc failed\n");
        return -1;
    }
    int py = yr, pm = mon, pd = day;
    pd--;
    if (pd == 0) {
        pm--;
        if (pm == 0) { pm = 12; py--; }
        pd = (pm == 2) ? (((py % 4 == 0 && py % 100 != 0) || py % 400 == 0) ? 29 : 28)
                       : ((pm == 4 || pm == 6 || pm == 9 || pm == 11) ? 30 : 31);
    }
    char cur[64], prev[64], cur_old[72], cur_tmp[72];
    snprintf(cur, sizeof(cur), "/var/log/hepu/%04d%02d%02d.log", yr, mon, day);
    snprintf(prev, sizeof(prev), "/var/log/hepu/%04d%02d%02d.log", py, pm, pd);
    snprintf(cur_old, sizeof(cur_old), "%s.old", cur);
    snprintf(cur_tmp, sizeof(cur_tmp), "%s.tmp", cur);
    vfs_unlink(cur);
    vfs_unlink(cur_old);
    vfs_unlink(cur_tmp);
    vfs_unlink("/var/log/hepu/.cursor");

    const char *line = "00000900 crossday previous day probe\n";
    int lw = ide_ext2_write_raw("/var/log/hepu", prev + 14, line, (uint32_t)strlen(line));
    if (lw != (int)strlen(line)) {
        serial_puts(0x3F8, "[LOGD32-CROSS] prev write failed\n");
        return -1;
    }
    int cw = ide_ext2_write_raw("/var/log/hepu", ".cross_cursor", "1", 1);
    if (cw != 1) {
        serial_puts(0x3F8, "[LOGD32-CROSS] cursor marker write failed\n");
        return -1;
    }
    ide_ext2_sync();
    serial_puts(0x3F8, "[LOGD32-CROSS] cur=");
    serial_puts(0x3F8, cur);
    serial_puts(0x3F8, " prev=");
    serial_puts(0x3F8, prev);
    serial_puts(0x3F8, " cursor=800 prev_seq=900\n");
    static const char *const argv[] = { "logd32.elf" };
    int rc = hepu_exec("logd32.elf", 1, argv);
    serial_puts(0x3F8, "[LOGD32-CROSS] logd rc=");
    serial_puthex(0x3F8, (uint32_t)rc);
    serial_puts(0x3F8, "\n");
    return rc;
}

/* 验收专用：清空事件环/历史环后灌 300 条事件，把盘上游标写成
 * “最旧事件序号 - 1”，让 logd32 从历史环补齐 300 条（热环只有 256 条）。
 * 只在 LOGD32_PROBE 构建注册命令。 */
int logd32_gap_probe(void)
{
    extern int ext2_mounted;
    extern void serial_puts(uint16_t, const char *);
    extern void serial_puthex(uint16_t, uint32_t);
    if (!ext2_mounted) {
        serial_puts(0x3F8, "[LOGD32-GAP] skipped (no ext2)\n");
        return -1;
    }
    /* 用 VFS unlink 清掉当天已写日志，避免游标回退测试把已落盘事件重复算进缺口；
     * 直接 ide_ext2_delete 会留下陈旧的 VFS inode 缓存，后续 O_CREAT 建不出新文件。 */
    char log_path[64];
    int h = 0, mi = 0, sec = 0, day = 0, mon = 0, yr = 0;
    if (rtc_get_time(&h, &mi, &sec, &day, &mon, &yr) == 0)
        snprintf(log_path, sizeof(log_path), "/var/log/hepu/%04d%02d%02d.log", yr, mon, day);
    else
        snprintf(log_path, sizeof(log_path), "/var/log/hepu/19700101.log");
    vfs_unlink(log_path);
    vfs_unlink("/var/log/hepu/.cursor");
    event_log_clear();
    for (uint32_t i = 0; i < EVENT_LOG_CAP + 44u; i++) {
        event_log_emit(EVENT_INFO, "gap", i, "gap flood %u", i);
    }
    uint32_t oldest = event_log_oldest_seq();
    uint32_t newest = event_log_newest_seq();
    char cursor[16];
    snprintf(cursor, sizeof(cursor), "%u", oldest - 1u);
    int cw = -1;
    for (int i = 0; i < 3; i++) {
        cw = ide_ext2_write_raw("/var/log/hepu", ".cursor", cursor, (uint32_t)strlen(cursor));
        if (cw == (int)strlen(cursor)) break;
        ide_ext2_sync();
    }
    if (cw != (int)strlen(cursor)) {
        serial_puts(0x3F8, "[LOGD32-GAP] cursor write failed\n");
        return -1;
    }
    ide_ext2_sync();
    serial_puts(0x3F8, "[LOGD32-GAP] cursor=");
    serial_puthex(0x3F8, oldest - 1u);
    serial_puts(0x3F8, " events=300 oldest=");
    serial_puthex(0x3F8, oldest);
    serial_puts(0x3F8, " newest=");
    serial_puthex(0x3F8, newest);
    serial_puts(0x3F8, "\n");
    static const char *const argv[] = { "logd32.elf" };
    int rc = hepu_exec("logd32.elf", 1, argv);
    serial_puts(0x3F8, "[LOGD32-GAP] logd rc=");
    serial_puthex(0x3F8, (uint32_t)rc);
    serial_puts(0x3F8, "\n");
    return rc;
}

/* 验收专用：把游标伪造成 1，但保留当日日志。emit=0 验证正常 boot 日志，
 * emit=1 再压一条新事件，验证只追加这 1 条而不是从 1 重放。 */
static int recover_probe_run(int emit)
{
    extern int ext2_mounted;
    extern void serial_puts(uint16_t, const char *);
    extern void serial_puthex(uint16_t, uint32_t);
    if (!ext2_mounted) {
        serial_puts(0x3F8, "[LOGD32-RECOVER] skipped (no ext2)\n");
        return -1;
    }
    vfs_unlink("/var/log/hepu/.cursor");
    int cw = -1;
    for (int i = 0; i < 3; i++) {
        cw = ide_ext2_write_raw("/var/log/hepu", ".cursor", "1", 1);
        if (cw == 1) break;
        ide_ext2_sync();
    }
    if (cw != 1) {
        serial_puts(0x3F8, "[LOGD32-RECOVER] cursor write failed\n");
        return -1;
    }
    ide_ext2_sync();
    if (emit) event_log_emit(EVENT_INFO, "recov", 1, "recover probe");
    serial_puts(0x3F8, "[LOGD32-RECOVER] cursor=1 newest=");
    serial_puthex(0x3F8, event_log_newest_seq());
    serial_puts(0x3F8, "\n");
    static const char *const argv[] = { "logd32.elf" };
    int rc = hepu_exec("logd32.elf", 1, argv);
    serial_puts(0x3F8, "[LOGD32-RECOVER] logd rc=");
    serial_puthex(0x3F8, (uint32_t)rc);
    serial_puts(0x3F8, "\n");
    return rc;
}

int logd32_recover_boot_probe(void) { return recover_probe_run(0); }
int logd32_recover_probe(void) { return recover_probe_run(1); }

/* 验收专用：写 syslog.conf，压一条事件，再让 logd32 把它发到 514。
 * 目标用 192.168.1.1，和 32 位 ip.c 的 192.168.1.100/24 默认同网段；
 * QEMU socket 后端由 net_sim 充当 ARP 应答方和接收端。 */
int logd32_syslog_probe(void)
{
    extern int ext2_mounted;
    extern void serial_puts(uint16_t, const char *);
    extern void serial_puthex(uint16_t, uint32_t);
    if (!ext2_mounted) {
        serial_puts(0x3F8, "[LOGD32-SYSLOG] skipped (no ext2)\n");
        return -1;
    }
    vfs_unlink("/var/log/hepu/syslog.conf");
#ifdef HEPU_LOGD32_TCP_PROBE
    const char conf[] = "192.168.1.1 514 tcp\n";
#else
    const char conf[] = "192.168.1.1 514\n";
#endif
    int cw = -1;
    for (int i = 0; i < 3; i++) {
        cw = ide_ext2_write_raw("/var/log/hepu", "syslog.conf", conf,
                                (int)sizeof(conf) - 1);
        if (cw == (int)sizeof(conf) - 1) break;
        ide_ext2_sync();
    }
    if (cw != (int)sizeof(conf) - 1) {
        serial_puts(0x3F8, "[LOGD32-SYSLOG] config write failed\n");
        return -1;
    }
    ide_ext2_sync();
    event_log_emit(EVENT_INFO, "syslog", 1, "remote syslog probe");
    serial_puts(0x3F8, "[LOGD32-SYSLOG] config=192.168.1.1:514");
#ifdef HEPU_LOGD32_TCP_PROBE
    serial_puts(0x3F8, " tcp");
#endif
    serial_puts(0x3F8, " newest=");
    serial_puthex(0x3F8, event_log_newest_seq());
    serial_puts(0x3F8, "\n");
    static const char *const argv[] = { "logd32.elf" };
    int rc = hepu_exec("logd32.elf", 1, argv);
    serial_puts(0x3F8, "[LOGD32-SYSLOG] logd rc=");
    serial_puthex(0x3F8, (uint32_t)rc);
    serial_puts(0x3F8, "\n");
    return rc;
}

#endif

void logd32_poll(void)
{
    extern int ext2_mounted;
    if (busy || !ext2_mounted || !initrd_ready()) return;

    uint32_t now = pit_get_seconds();
    if (now == 0) return;                 /* PIT 尚未起跳，等下一圈 */
    if (last_sec == 0) { last_sec = now; return; }
    if ((uint32_t)(now - last_sec) < LOGD32_PERIOD_SEC) return;

    last_sec = now;
    busy = 1;
    static const char *const argv[] = { "logd32.elf" };
    int rc = hepu_exec("logd32.elf", 1, argv);
#ifdef HEPU_LOGD32_PROBE
    /* 只在验收构建打印每次节拍；发布构建静默，避免 6s 串口刷屏。
     * 放在 exec 返回后，避免 worker 内部串口日志把 "rc=" 截成两半。 */
    extern void serial_puts(uint16_t, const char *);
    extern void serial_puthex(uint16_t, uint32_t);
    serial_puts(0x3F8, "[LOGD32] periodic done rc=");
    serial_puthex(0x3F8, (uint32_t)rc);
    serial_puts(0x3F8, "\n");
#endif
    (void)rc;
    busy = 0;
}
