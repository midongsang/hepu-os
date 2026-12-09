/* install64.elf - 赫普OS 64位 系统安装向导
 *
 * 流程: 读源盘分区表 -> 菜单(试用/一键安装/自定义) -> 克隆引导链(MBR+GPT+ESP) ->
 *       源盘 rootfs 原样扇区拷进目标盘 P1 -> 格式化 P2/P3 -> 重启。
 *
 * OPEN-04 修复要点:
 *  - syscall 号改用内核唯一真源 kernel/include/syscall.h 宏(旧版硬编码 1/2/6/26/27/28/31
 *    与 64 位分发表整体错位, 一启动就是 "Unimplemented syscall")。
 *  - 裸盘读写 / mkfs / reboot 由内核侧安装器白名单放行(见 user_process.c)。
 *  - 引导链与 rootfs 一律写目标盘 drive1(旧版 MBR 误写回源盘 drive0)。
 *  - UEFI 启动链(保护性 MBR + GPT 主/备表 + ESP FAT32: BOOTX64.EFI/KERNEL64.BIN/
 *    HEPBOOT.CFG)与源盘 rootfs ext2 一并按扇区克隆到目标盘对应 LBA; P1 保留拷入的
 *    完整 rootfs, 不再 mkfs。
 *  - 空白目标盘(MBR 无 0x55AA 签名)视为无人值守安装介质, 自动走一键安装; 已有系统
 *    的盘才进交互菜单。
 */
#include <stdint.h>
#include <stddef.h>
#include "syscall.h"   /* SYS_READ/WRITE/EXIT/DISK_READ/DISK_WRITE/REBOOT/MKFS */

/* UEFI 镜像布局(与 tools/build_uefi_dual.py 一致) */
#define DISK_SECTORS   524288u    /* 256MiB / 512B */
#define ESP_START      2048u      /* ESP(FAT32) 起始 LBA, 1MiB 对齐 */
#define ESP_SECTORS    262144u    /* 128MiB */
#define GPT_PRIM_LBA   1u         /* GPT 主表: 头 LBA1 + 条目 LBA2..33 */
#define GPT_PRIM_SECT  33u
#define GPT_BAK_LBA    524256u    /* 备份条目 + 备份头(盘尾 33 扇区内) */
#define GPT_BAK_SECT   32u

static long syscall1(long n, long a)
{
    long r;
    __asm__ volatile("syscall" : "=a"(r) : "a"(n), "D"(a)
                     : "rcx", "r11", "memory");
    return r;
}

static long syscall3(long n, long a, long b, long c)
{
    long r;
    __asm__ volatile("syscall"
                     : "=a"(r)
                     : "a"(n), "D"(a), "S"(b), "d"(c)
                     : "rcx", "r11", "memory");
    return r;
}

static long syscall4(long n, long a, long b, long c, long d)
{
    long r;
    register long r10 asm("r10") = d;
    __asm__ volatile("syscall"
                     : "=a"(r)
                     : "a"(n), "D"(a), "S"(b), "d"(c), "r"(r10)
                     : "rcx", "r11", "memory");
    return r;
}

static long syscall5(long n, long a, long b, long c, long d, long e)
{
    long r;
    register long r10 asm("r10") = d;
    register long r8 asm("r8") = e;
    __asm__ volatile("syscall"
                     : "=a"(r)
                     : "a"(n), "D"(a), "S"(b), "d"(c), "r"(r10), "r"(r8)
                     : "rcx", "r11", "memory");
    return r;
}

/* ---- 磁盘/格式化/重启封装（号取自 syscall.h，drive: 0=源盘 1=目标盘） ---- */
static long disk_read(uint32_t lba, void *buf, uint32_t count, int drive)
{
    return syscall4(SYS_DISK_READ, (long)lba, (long)buf, (long)count, drive);
}

static long disk_write(uint32_t lba, const void *buf, uint32_t count, int drive)
{
    return syscall4(SYS_DISK_WRITE, (long)lba, (long)buf, (long)count, drive);
}

static long mkfs_part(uint32_t lba, uint32_t sectors, const char *label, int drive)
{
    return syscall5(SYS_MKFS, (long)lba, (long)sectors, (long)label,
                    0x4D4B4653u, drive);
}

static void system_reboot(void)
{
    syscall1(SYS_REBOOT, 0);
}

static void putstr(const char *s);
static void putdec(unsigned int v);

/* 源盘 GPT 里的 ESP 实际起止：安装器不应把 ESP 大小写死成 128MiB。
 * 读取 GPT 头 -> 第一个 ESP 类型条目 -> 起始/结束 LBA，失败才回退默认值。 */
static uint32_t g_esp_start = ESP_START;
static uint32_t g_esp_secs  = ESP_SECTORS;

static uint32_t rd32(const unsigned char *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static uint64_t rd64(const unsigned char *p)
{
    return (uint64_t)rd32(p) | ((uint64_t)rd32(p + 4) << 32);
}
static int bytes_eq(const unsigned char *a, const unsigned char *b, int n)
{
    for (int i = 0; i < n; i++) if (a[i] != b[i]) return 0;
    return 1;
}
static int detect_source_esp(void)
{
    static const unsigned char esp_guid[16] = {
        0x28,0x73,0x2a,0xc1,0x1f,0xf8,0xd2,0x11,
        0xba,0x4b,0x00,0xa0,0xc9,0x3e,0xc9,0x3b
    };
    unsigned char hdr[512];
    if (disk_read(1, hdr, 1, 0) < 0) return -1;
    if (!(hdr[0]=='E' && hdr[1]=='F' && hdr[2]=='I' && hdr[3]==' ' &&
          hdr[4]=='P' && hdr[5]=='A' && hdr[6]=='R' && hdr[7]=='T')) return -1;
    uint64_t ent_lba = rd64(hdr + 72);
    uint32_t num = rd32(hdr + 80), esz = rd32(hdr + 84);
    if (esz < 128 || esz > 512 || num == 0) return -1;
    unsigned char sec[512];
    for (uint32_t i = 0; i < num && i < 4; i++) {
        uint64_t off = (uint64_t)i * esz;
        if (disk_read((uint32_t)(ent_lba + off / 512), sec, 1, 0) < 0) return -1;
        const unsigned char *e = sec + (off % 512);
        if (!bytes_eq(e, esp_guid, 16)) continue;
        uint64_t start = rd64(e + 32), end = rd64(e + 40);
        if (start == 0 || end < start || end >= DISK_SECTORS) return -1;
        g_esp_start = (uint32_t)start;
        g_esp_secs  = (uint32_t)(end - start + 1);
        putstr("  源盘 GPT ESP: LBA="); putdec(g_esp_start);
        putstr(" 扇区="); putdec(g_esp_secs); putstr("\n");
        return 0;
    }
    return -1;
}

/* 协作式让出 CPU: 整盘拷贝是长任务, 每批 yield 一次, 避免被未响应看门狗误杀。 */
static void yield_cpu(void)
{
    /* 2026-12-02 OPEN-04: 原实现的 SYS_LNX64_SCHED_YIELD 在当前 64 位调度器下
     * 会把安装器切走且不再切回；SYS_SLEEP 在连续 hlt 后也会卡住。安装器是长
     * 任务，这里不主动让出，靠 PIT 抢占；拷贝完成即退出。 */
    (void)0;
}

static void putstr(const char *s)
{
    size_t len = 0;
    while (s[len]) len++;
    syscall3(SYS_WRITE, 1, (long)s, (long)len);
}

static void putchar(char c)
{
    syscall3(SYS_WRITE, 1, (long)&c, 1);
}

static void puthex(unsigned int v)
{
    const char h[] = "0123456789ABCDEF";
    char buf[12];
    int i = 0;
    buf[i++] = '0'; buf[i++] = 'x';
    if (v == 0) { buf[i++] = '0'; }
    else {
        int started = 0;
        for (int b = 28; b >= 0; b -= 4) {
            int d = (v >> b) & 0xF;
            if (d || started) { buf[i++] = h[d]; started = 1; }
        }
    }
    buf[i] = 0;
    putstr(buf);
}

static void putdec(unsigned int v)
{
    char buf[12];
    int i = 11;
    buf[i] = 0;
    if (v == 0) buf[--i] = '0';
    while (v) { buf[--i] = '0' + (v % 10); v /= 10; }
    putstr(buf + i);
}

static void menu(void)
{
    putstr("\n===== 赫普OS 64位 安装向导 =====\n");
    putstr("  1. 试用系统（不写盘）\n");
    putstr("  2. 一键安装（推荐）\n");
    putstr("  3. 自定义分区安装\n");
    putstr("请输入选择: ");
}

static char read_key(void)
{
    char c = 0;
    while (1) {
        long r = syscall3(SYS_READ, 0, (long)&c, 1);
        if (r > 0) break;
    }
    return c;
}

/* 源盘根分区(0x83)位置，从源盘 MBR 解析得到 */
static uint32_t sys_start = 0;
static uint32_t sys_sec = 0;

/* 目标盘原有 P2(/cfg) 的位置。重装时若布局未变且 P2 仍是 ext2，
 * 不格式化 P2，保留用户配置；布局变化时不能安全搬运，明确放弃保留。 */
static uint32_t old_p2_start = 0;
static uint32_t old_p2_secs = 0;

static int rd_ext2_magic(uint32_t lba, uint32_t secs, int drive)
{
    unsigned char sb[2048];
    if (secs < 4) return 0;
    if (disk_read(lba + 2, sb, 4, drive) < 0) return 0;
    return (sb[56] == 0x53 && sb[57] == 0xEF);
}

/* 从目标盘 MBR 找第二个 0x83 项作为旧 P2；旧安装器没有 P2 项时返回 0。 */
static int target_mbr_valid = 0;
static void detect_old_p2(void)
{
    unsigned char mbr[512];
    old_p2_start = 0;
    old_p2_secs = 0;
    target_mbr_valid = 0;
    if (disk_read(0, mbr, 1, 1) < 0) return;
    if (mbr[510] != 0x55 || mbr[511] != 0xAA) return;
    target_mbr_valid = 1;
    int seen = 0;
    for (int i = 0; i < 4; i++) {
        unsigned char *e = mbr + 446 + i * 16;
        if (e[4] != 0x83) continue;
        if (seen == 1) {
            old_p2_start = rd32(e + 8);
            old_p2_secs = rd32(e + 12);
            return;
        }
        seen++;
    }
}

/* 在克隆来的 MBR 上补 P2/P3 分区项。根分区所在槽之后依次放 P2/P3，
 * 保留槽 0（UEFI 保护性 MBR）和根分区槽不动。 */
static int patch_target_partitions(uint32_t p2_start, uint32_t p2_secs,
                                   uint32_t p3_start, uint32_t p3_secs)
{
    unsigned char mbr[512];
    if (disk_read(0, mbr, 1, 1) < 0) return -1;
    int root_slot = -1;
    for (int i = 0; i < 4; i++) {
        unsigned char *e = mbr + 446 + i * 16;
        if (e[4] == 0x83) { root_slot = i; break; }
    }
    if (root_slot < 0 || root_slot + 2 > 3) return -1;
    for (int k = 0; k < 2; k++) {
        unsigned char *e = mbr + 446 + (root_slot + 1 + k) * 16;
        for (int b = 0; b < 16; b++) e[b] = 0;
        e[4] = 0x83;
        uint32_t lba = k == 0 ? p2_start : p3_start;
        uint32_t secs = k == 0 ? p2_secs : p3_secs;
        e[8]  = (unsigned char)(lba & 0xFF);
        e[9]  = (unsigned char)((lba >> 8) & 0xFF);
        e[10] = (unsigned char)((lba >> 16) & 0xFF);
        e[11] = (unsigned char)((lba >> 24) & 0xFF);
        e[12] = (unsigned char)(secs & 0xFF);
        e[13] = (unsigned char)((secs >> 8) & 0xFF);
        e[14] = (unsigned char)((secs >> 16) & 0xFF);
        e[15] = (unsigned char)((secs >> 24) & 0xFF);
    }
    mbr[510] = 0x55; mbr[511] = 0xAA;
    return disk_write(0, mbr, 1, 1);
}

/* 把源盘 drive0 的 [src_lba, src_lba+secs) 扇区原样克隆到目标盘 drive1 同布局。
 * 全零批跳过写盘: ESP 大部分簇为空, 逐批 FLUSH CACHE 是主要耗时, 空簇对端本就
 * 全零, 不必回写。 */
static int clone_region(uint32_t src_lba, uint32_t dst_lba, uint32_t secs)
{
    static unsigned char secbuf[32768];   /* 64 扇区一批 */
    uint32_t off = 0;
    while (off < secs) {
        uint32_t cnt = secs - off; if (cnt > 64) cnt = 64;
        if (disk_read(src_lba + off, secbuf, cnt, 0) < 0) {
            putstr("ERROR: 读源盘区域失败 LBA="); putdec(src_lba + off); putstr("\n");
            return -1;
        }
        int nz = 0;
        for (uint32_t b = 0; b < cnt * 512; b++) {
            if (secbuf[b]) { nz = 1; break; }
        }
        if (nz && disk_write(dst_lba + off, secbuf, cnt, 1) < 0) {
            putstr("ERROR: 写目标盘区域失败 LBA="); putdec(dst_lba + off); putstr("\n");
            return -1;
        }
        off += cnt;
        yield_cpu();
    }
    return 0;
}

int main(void)
{
    unsigned char mbr[512];

    putstr("\n赫普OS 64位 安装程序 (OPEN-04)\n");

    /* [1/5] 读源盘 MBR，打印分区，定位根分区 */
    putstr("\n[1/5] 读取源盘分区表...\n");
    if (disk_read(0, mbr, 1, 0) < 0) {
        putstr("ERROR: 读取MBR失败\n");
        syscall1(SYS_EXIT, 1);
    }
    if (mbr[510] != 0x55 || mbr[511] != 0xAA) {
        putstr("ERROR: MBR 签名无效\n");
        syscall1(SYS_EXIT, 1);
    }
    for (int i = 0; i < 4; i++) {
        unsigned char type = mbr[446 + i * 16 + 4];
        uint32_t lba = (uint32_t)mbr[446 + i * 16 + 8]
                     | ((uint32_t)mbr[446 + i * 16 + 9] << 8)
                     | ((uint32_t)mbr[446 + i * 16 + 10] << 16)
                     | ((uint32_t)mbr[446 + i * 16 + 11] << 24);
        uint32_t secs = (uint32_t)mbr[446 + i * 16 + 12]
                     | ((uint32_t)mbr[446 + i * 16 + 13] << 8)
                     | ((uint32_t)mbr[446 + i * 16 + 14] << 16)
                     | ((uint32_t)mbr[446 + i * 16 + 15] << 24);
        putstr("  分区 "); putchar('1' + i);
        putstr(": 类型="); puthex(type);
        putstr(" LBA="); putdec(lba);
        putstr(" 扇区="); putdec(secs);
        putstr("\n");
        if (type == 0x83 && sys_sec == 0) {
            sys_start = lba;
            sys_sec = secs;
        }
    }
    if (sys_sec == 0) {
        putstr("WARN: 源盘未找到 0x83 根分区，rootfs 拷贝将跳过\n");
    }

    /* 探测目标盘是否为空白盘: 无 0x55AA 签名即视为无人值守安装, 自动一键安装。
     * 复用 detect_old_p2 的同一次读盘结果，避免 IDE 目标盘首次读偶发失败时
     * 明明有 MBR 却被判成空白盘。 */
    detect_old_p2();
    int blank_target = !target_mbr_valid;

    /* 菜单循环: 已有系统的盘才等待交互选择; 空白盘自动选 2。 */
    char choice = 0;
    if (blank_target) {
        choice = '2';
        putstr("[AUTO] 目标盘为空白盘, 自动选择一键安装\n");
    } else {
        for (;;) {
            menu();
            choice = read_key();
            putchar(choice);
            putchar('\n');
            if (choice == '1' || choice == '2' || choice == '3') break;
            putstr("无效选择，请重试。\n");
        }
    }
    if (choice == '1') {
        putstr("\n试用模式: 返回系统，不写盘。\n");
        syscall1(SYS_EXIT, 0);
    }

    /* [2/5] 目标盘分区布局: P1 与源盘根分区同位; 剩余空间二分给 P2/P3, 不越盘尾。 */
    uint32_t p1_start = sys_start;
    uint32_t sys_sec2 = sys_sec;
    uint32_t p2_start = p1_start + sys_sec2;
    /* 盘尾 33 扇区是 GPT 备份表, P2/P3 不得进入, 否则 mkfs 会覆盖备份 GPT。 */
    uint32_t remaining = GPT_BAK_LBA - p2_start;
    uint32_t p2_sec = remaining / 2;
    uint32_t p3_start = p2_start + p2_sec;
    uint32_t p3_sec = remaining - p2_sec;

    int preserve_cfg = 0;
    if (old_p2_start && old_p2_start == p2_start &&
        old_p2_secs >= p2_sec && rd_ext2_magic(old_p2_start, old_p2_secs, 1)) {
        preserve_cfg = 1;
    }

    putstr("\n[2/5] 目标盘分区布局:\n");
    putstr("  P1(系统) LBA="); putdec(p1_start);  putstr(" 扇区="); putdec(sys_sec2); putstr("\n");
    putstr("  P2(配置) LBA="); putdec(p2_start);  putstr(" 扇区="); putdec(p2_sec);  putstr("\n");
    putstr("  P3(自由) LBA="); putdec(p3_start);  putstr(" 扇区="); putdec(p3_sec);   putstr("\n");
    if (preserve_cfg) {
        putstr("  [保留] 目标 P2 已有 ext2 /cfg，不格式化\n");
    }

    /* [3/5] 克隆 UEFI 引导链到目标盘 drive1:
     *   LBA0      保护性/混合 MBR
     *   LBA1..33  GPT 主表(头 + 条目)
     *   LBA2048.. ESP FAT32(BOOTX64.EFI + KERNEL64.BIN + HEPBOOT.CFG)
     *   盘尾      GPT 备份表
     * 说明: 本镜像为 UEFI 引导, 旧版从 LBA34/LBA2000 拷 legacy stage2/kernel 的区域
     * 在 GPT/FAT 盘上并非有效 legacy 引导扇区, 拷过去也无法 BIOS 启动, 故改为整段克隆
     * GPT+ESP。 */
    putstr("\n[3/5] 克隆引导链(MBR + GPT + ESP) ...\n");
    if (detect_source_esp() < 0) {
        putstr("[WARN] 源盘 GPT 无有效 ESP 条目，回退默认 LBA=");
        putdec(ESP_START); putstr(" 扇区="); putdec(ESP_SECTORS); putstr("\n");
    }
    if (clone_region(0, 0, 1) < 0) { putstr("ERROR: 克隆 MBR 失败\n"); syscall1(SYS_EXIT, 1); }
    putstr("  MBR 已克隆。\n");
    if (patch_target_partitions(p2_start, p2_sec, p3_start, p3_sec) < 0) {
        putstr("ERROR: 写入目标 P2/P3 分区项失败\n");
        syscall1(SYS_EXIT, 1);
    }
    putstr("  MBR 已补 P2/P3 分区项。\n");
    if (clone_region(GPT_PRIM_LBA, GPT_PRIM_LBA, GPT_PRIM_SECT) < 0) {
        putstr("ERROR: 克隆 GPT 主表失败\n"); syscall1(SYS_EXIT, 1);
    }
    putstr("  GPT 主表已克隆。\n");
    if (clone_region(g_esp_start, g_esp_start, g_esp_secs) < 0) {
        putstr("ERROR: 克隆 ESP 失败\n"); syscall1(SYS_EXIT, 1);
    }
    putstr("  ESP 已克隆。\n");
    if (clone_region(GPT_BAK_LBA, GPT_BAK_LBA, GPT_BAK_SECT) < 0) {
        putstr("WARN: 克隆 GPT 备份表失败\n");
    } else {
        putstr("  GPT 备份表已克隆。\n");
    }

    /* [4/5] 源盘根分区 rootfs ext2 按扇区原样拷进目标盘 P1。
     * 拷入的是本次构建打进安装介质的 rootfs(/bin 程序/系统配置/字体/壁纸与目录结构);
     * P1 保留这份 ext2, 不再 mkfs。 */
    putstr("\n[4/5] 拷贝 rootfs 到 P1 ...\n");
    uint32_t copy_sec = sys_sec;
    if (sys_sec2 < copy_sec) copy_sec = sys_sec2;
    if (copy_sec == 0) {
        putstr("ERROR: 源盘根分区大小为 0，无法拷贝 rootfs\n");
    } else if (clone_region(sys_start, p1_start, copy_sec) < 0) {
        putstr("ERROR: rootfs 拷贝失败\n");
    } else {
        putstr("rootfs 拷贝完成, 扇区="); putdec(copy_sec); putstr("\n");
    }

    /* [5/5] 格式化 P2(配置) / P3(自由); P1 已含 rootfs, 不格式化。
     * 同布局重装且目标 P2 仍是 ext2 时跳过 P2，保留 /cfg。 */
    putstr("\n[5/5] 格式化 P2/P3 ...\n");
    if (preserve_cfg) {
        putstr("P2 保留现有 ext2 (/cfg 不格式化)\n");
    } else if (mkfs_part(p2_start, p2_sec, "P2", 1) < 0) {
        putstr("P2 mkfs 失败\n");
    } else {
        putstr("P2 格式化完成\n");
    }
    if (mkfs_part(p3_start, p3_sec, "P3", 1) < 0) {
        putstr("P3 mkfs 失败\n");
    } else {
        putstr("P3 格式化完成\n");
    }

    putstr("\n安装完成，即将重启...\n");
    system_reboot();
    for (;;) { }
    return 0;
}

/* user.ld 入口 = _start; 包一层调用 main 并按返回值退出。 */
void _start(void)
{
    int rc = main();
    syscall1(SYS_EXIT, rc);
    for (;;) { }
}
