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

#define LOGD32_PERIOD_SEC 6u

static uint32_t last_sec;
static int busy;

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
