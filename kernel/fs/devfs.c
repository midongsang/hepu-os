/* ============================================================================
 * 赫普OS - devfs 设备文件系统
 * /dev/null, /dev/zero, /dev/fb0 (帧缓冲), /dev/mem, /dev/console,
 * /dev/rocfg (只读配置样例设备)
 *
 * VFS 契约 (docs/design/UNIX_LESSONS.md 第一节):
 *   - 注册到 vfs_file_ops_t 的 read/write 是用户通道包装: ubuf 为用户指针,
 *     经 vfs_op_read_user/vfs_op_write_user 在内核暂存缓冲与用户空间之间
 *     搬运, 包装函数体不直接解引用 ubuf;
 *   - 真正的设备 IO 在 *_core 里完成, kbuf 为内核缓冲, 供内部通道
 *     vfs_read_kernel/vfs_write_kernel 直调;
 *   - ops 表为编译期 static const, 不得运行时替换。
 * ========================================================================== */

#include <stdint.h>
#include "vfs.h"
#include "vga.h"
#include "vga_gfx.h"
#include "string.h"

/* 用户指针范围校验 (arch/x86/sys_mem.c), 仅用于"丢弃型"写设备的可达性确认 */
extern int user_ptr_valid(const void *ptr, uint32_t size);

/* ----------------------------------------------------------------------------
 * /dev/null: 读取返回0, 写入丢弃
 * -------------------------------------------------------------------------- */
static int dev_null_read(vfs_node_t *node, uint32_t offset, void *ubuf, uint32_t size)
{
    (void)node; (void)offset; (void)ubuf; (void)size;
    return 0;  /* EOF */
}

static int dev_null_write_core(vfs_node_t *node, uint32_t offset, const void *kbuf, uint32_t size)
{
    (void)node; (void)offset; (void)kbuf;
    return (int)size;  /* 丢弃所有数据 */
}

static int dev_null_write(vfs_node_t *node, uint32_t offset, const void *ubuf, uint32_t size)
{
    /* null 不回读内容, 无需拷贝; 仅确认用户指针可达, 避免向非法地址探读。
     * 内容直接丢弃, 不把 ubuf 转发给 core。 */
    if (size > 0 && !user_ptr_valid(ubuf, size)) return -1;
    return dev_null_write_core(node, offset, NULL, size);
}

static const vfs_file_ops_t null_ops = {
    .read = dev_null_read,
    .write = dev_null_write,
    .write_core = dev_null_write_core,
};

/* ----------------------------------------------------------------------------
 * /dev/zero: 读取返回全0, 写入丢弃
 * -------------------------------------------------------------------------- */
static int dev_zero_read_core(vfs_node_t *node, uint32_t offset, void *kbuf, uint32_t size)
{
    (void)node; (void)offset;
    memset(kbuf, 0, size);
    return (int)size;
}

static int dev_zero_read(vfs_node_t *node, uint32_t offset, void *ubuf, uint32_t size)
{
    return vfs_op_read_user(node, offset, ubuf, size, dev_zero_read_core);
}

static const vfs_file_ops_t zero_ops = {
    .read = dev_zero_read,
    .write = dev_null_write,
    .read_core = dev_zero_read_core,
    .write_core = dev_null_write_core,
};

/* ----------------------------------------------------------------------------
 * /dev/fb0: 帧缓冲设备
 * -------------------------------------------------------------------------- */
static int dev_fb0_read_core(vfs_node_t *node, uint32_t offset, void *kbuf, uint32_t size)
{
    (void)node;
    uint8_t *fb = gfx_get_framebuffer();
    uint32_t fb_size = 320 * 200;

    if (offset >= fb_size) return 0;
    if (offset + size > fb_size) size = fb_size - offset;

    memcpy(kbuf, fb + offset, size);
    return (int)size;
}

static int dev_fb0_read(vfs_node_t *node, uint32_t offset, void *ubuf, uint32_t size)
{
    return vfs_op_read_user(node, offset, ubuf, size, dev_fb0_read_core);
}

static int dev_fb0_write_core(vfs_node_t *node, uint32_t offset, const void *kbuf, uint32_t size)
{
    (void)node;
    uint8_t *fb = gfx_get_framebuffer();
    uint32_t fb_size = 320 * 200;

    if (offset >= fb_size) return 0;
    if (offset + size > fb_size) size = fb_size - offset;

    memcpy(fb + offset, kbuf, size);
    return (int)size;
}

static int dev_fb0_write(vfs_node_t *node, uint32_t offset, const void *ubuf, uint32_t size)
{
    return vfs_op_write_user(node, offset, ubuf, size, dev_fb0_write_core);
}

static const vfs_file_ops_t fb0_ops = {
    .read = dev_fb0_read,
    .write = dev_fb0_write,
    .read_core = dev_fb0_read_core,
    .write_core = dev_fb0_write_core,
};

/* ----------------------------------------------------------------------------
 * /dev/mem: 物理内存
 * -------------------------------------------------------------------------- */
static int dev_mem_read_core(vfs_node_t *node, uint32_t offset, void *kbuf, uint32_t size)
{
    (void)node;
    memcpy(kbuf, (void *)offset, size);
    return (int)size;
}

static int dev_mem_read(vfs_node_t *node, uint32_t offset, void *ubuf, uint32_t size)
{
    return vfs_op_read_user(node, offset, ubuf, size, dev_mem_read_core);
}

static int dev_mem_write_core(vfs_node_t *node, uint32_t offset, const void *kbuf, uint32_t size)
{
    (void)node;
    memcpy((void *)offset, kbuf, size);
    return (int)size;
}

static int dev_mem_write(vfs_node_t *node, uint32_t offset, const void *ubuf, uint32_t size)
{
    return vfs_op_write_user(node, offset, ubuf, size, dev_mem_write_core);
}

static const vfs_file_ops_t mem_ops = {
    .read = dev_mem_read,
    .write = dev_mem_write,
    .read_core = dev_mem_read_core,
    .write_core = dev_mem_write_core,
};

/* ----------------------------------------------------------------------------
 * /dev/console: V3.87 兼容层标准流——Linux ELF 程序 write(1,..) 输出到
 * VGA 文本屏幕, read(0,..) 从键盘读取 (APK 式沙箱内虚拟终端).
 * -------------------------------------------------------------------------- */
static int dev_console_read_core(vfs_node_t *node, uint32_t offset, void *kbuf, uint32_t size)
{
    (void)node; (void)offset;
    extern int keyboard_try_getchar(char *c);   /* V3.87 B-3: 非阻塞读取, 无输入立即返回 0 (POSIX read 语义)
                                                 * 原 keyboard_getchar 阻塞 HLT 等键盘, QEMU 无输入时
                                                 * winargs ReadFile 永久卡死, 后续 GetTickCount/Sleep 不执行 */
    uint8_t *out = (uint8_t *)kbuf;
    uint32_t n = 0;
    while (n < size) {
        char c;
        if (!keyboard_try_getchar(&c)) break;
        out[n++] = (uint8_t)c;
    }
    return (int)n;
}

static int dev_console_read(vfs_node_t *node, uint32_t offset, void *ubuf, uint32_t size)
{
    return vfs_op_read_user(node, offset, ubuf, size, dev_console_read_core);
}

static int dev_console_write_core(vfs_node_t *node, uint32_t offset, const void *kbuf, uint32_t size)
{
    (void)node; (void)offset;
    const char *s = (const char *)kbuf;
    extern void serial_putc(uint16_t port, char c);
    for (uint32_t i = 0; i < size; i++) {
        vga_putc(s[i]);
        serial_putc(0x3F8, s[i]);
    }
    return (int)size;
}

static int dev_console_write(vfs_node_t *node, uint32_t offset, const void *ubuf, uint32_t size)
{
    return vfs_op_write_user(node, offset, ubuf, size, dev_console_write_core);
}

/* 导出给兼容层兜底重建 /dev/console 时复用同一张 const 表 (binfmt_elf.c) */
const vfs_file_ops_t console_ops = {
    .read = dev_console_read,
    .write = dev_console_write,
    .read_core = dev_console_read_core,
    .write_core = dev_console_write_core,
};

/* ----------------------------------------------------------------------------
 * /dev/rocfg: 只读配置设备——契约验收样例。
 * 新增一种设备只实现 open/read/close 三个函数并注册 const ops 表,
 * 不需要改动任何调用方代码。write/ioctl 留空。
 * -------------------------------------------------------------------------- */
static const char rocfg_blob[] = "HEPU VFS CONTRACT v1: /dev/rocfg read-only device\n";

static int dev_rocfg_open(vfs_node_t *node, int flags)
{
    (void)node; (void)flags;
    return 0;
}

static int dev_rocfg_read_core(vfs_node_t *node, uint32_t offset, void *kbuf, uint32_t size)
{
    (void)node;
    uint32_t total = (uint32_t)sizeof(rocfg_blob) - 1;  /* 去掉末尾 NUL */
    if (offset >= total) return 0;
    if (offset + size > total) size = total - offset;
    memcpy(kbuf, rocfg_blob + offset, size);
    return (int)size;
}

static int dev_rocfg_read(vfs_node_t *node, uint32_t offset, void *ubuf, uint32_t size)
{
    return vfs_op_read_user(node, offset, ubuf, size, dev_rocfg_read_core);
}

static int dev_rocfg_close(vfs_node_t *node)
{
    (void)node;
    return 0;
}

static const vfs_file_ops_t rocfg_ops = {
    .open = dev_rocfg_open,
    .close = dev_rocfg_close,
    .read = dev_rocfg_read,
    .read_core = dev_rocfg_read_core,
};

/* 契约自检: 经内核内部通道读一次 /dev/rocfg, 内容打到串口留证 */
static void dev_rocfg_selftest(void)
{
    extern void serial_puts(uint16_t port, const char *s);
    int fd = vfs_open("/dev/rocfg", VFS_O_RDONLY);
    if (fd < 0) {
        serial_puts(0x3F8, "[DEVFS] rocfg selftest: open FAIL\n");
        return;
    }
    char buf[96];
    int n = vfs_read_kernel(fd, buf, (uint32_t)(sizeof(buf) - 1));
    vfs_close(fd);
    if (n < 0) {
        serial_puts(0x3F8, "[DEVFS] rocfg selftest: read FAIL\n");
        return;
    }
    buf[n] = '\0';
    serial_puts(0x3F8, "[DEVFS] rocfg selftest: ");
    serial_puts(0x3F8, buf);
    serial_puts(0x3F8, "\n");
}

/* 初始化devfs */
int devfs_init(void)
{
    vfs_node_t *root = vfs_get_root();

    /* 创建 /dev 目录 */
    vfs_node_t *dev = vfs_create_node("dev", VFS_DIRECTORY);
    vfs_add_child(root, dev);

    /* /dev/null */
    vfs_node_t *null = vfs_create_node("null", VFS_CHAR_DEVICE);
    null->ops = &null_ops;
    vfs_add_child(dev, null);

    /* /dev/zero */
    vfs_node_t *zero = vfs_create_node("zero", VFS_CHAR_DEVICE);
    zero->ops = &zero_ops;
    vfs_add_child(dev, zero);

    /* /dev/fb0 */
    vfs_node_t *fb0 = vfs_create_node("fb0", VFS_CHAR_DEVICE);
    fb0->size = 320 * 200;
    fb0->ops = &fb0_ops;
    vfs_add_child(dev, fb0);

    /* /dev/console: V3.87 兼容层标准流 */
    vfs_node_t *console = vfs_create_node("console", VFS_CHAR_DEVICE);
    console->ops = &console_ops;
    vfs_add_child(dev, console);

    /* /dev/mem */
    vfs_node_t *mem = vfs_create_node("mem", VFS_CHAR_DEVICE);
    mem->size = 0xFFFFFFFF;
    mem->ops = &mem_ops;
    vfs_add_child(dev, mem);

    /* /dev/rocfg: 只读配置样例设备 */
    vfs_node_t *rocfg = vfs_create_node("rocfg", VFS_CHAR_DEVICE);
    rocfg->size = (uint32_t)sizeof(rocfg_blob) - 1;
    rocfg->ops = &rocfg_ops;
    vfs_add_child(dev, rocfg);

    vga_puts("[DEVFS] device fs init: null, zero, fb0, mem, console, rocfg\n");

    dev_rocfg_selftest();
    return 0;
}
