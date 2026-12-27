/* 赫普OS S3d-2：64 位 ring3 系统工具 ABI（唯一事实源）。
 * Device Manager / Disk Manager / Log Viewer / Settings System 只通过
 * SYS_SYSTOOLS(267) 读取真实后端；不做假设备、假更新、假磁盘。
 *
 * 只读快照（任意 ring3 可调用）：DEV_SNAPSHOT / DISK_SNAPSHOT /
 *   LOG_SNAPSHOT / REG_SNAPSHOT / ASSOC_SNAPSHOT / CLOCK_SNAPSHOT。
 * 受控动作：USB_MOUNT / USB_UMOUNT / FSCK 仅 /bin/systools_gui.elf 与
 *   /bin/settings_gui.elf；LOG_CLEAR 仅 /bin/systools_gui.elf。
 */
#ifndef HEPU_SYSTOOLS_H
#define HEPU_SYSTOOLS_H

#include <stdint.h>

#define HEPU_SYSTOOLS_ABI 1u

/* SYS_SYSTOOLS 的 cmd */
#define HEPU_SYS_CMD_DEV_SNAPSHOT    1u  /* a2 = hepu_sys_devices_t* */
#define HEPU_SYS_CMD_DISK_SNAPSHOT   2u  /* a2 = hepu_sys_disk_t* */
#define HEPU_SYS_CMD_USB_MOUNT       3u  /* 受控动作，返回 rc（0=成功） */
#define HEPU_SYS_CMD_USB_UMOUNT      4u  /* 受控动作，返回 rc（0=成功） */
#define HEPU_SYS_CMD_FSCK            5u  /* 受控动作，返回 rc（0=通过） */
#define HEPU_SYS_CMD_LOG_SNAPSHOT    6u  /* a2 = hepu_sys_log_t* */
#define HEPU_SYS_CMD_LOG_CLEAR       7u  /* 受控动作，仅 systools_gui */
#define HEPU_SYS_CMD_REG_SNAPSHOT    8u  /* a2 = hepu_sys_registry_t* */
#define HEPU_SYS_CMD_ASSOC_SNAPSHOT  9u  /* a2 = hepu_sys_assoc_list_t* */
#define HEPU_SYS_CMD_CLOCK_SNAPSHOT  10u /* a2 = hepu_sys_clock_t* */

#define HEPU_SYS_PCI_MAX      40u
#define HEPU_SYS_DRV_MAX      32u
#define HEPU_SYS_DRV_NAME     16u
#define HEPU_SYS_DRV_CAT      12u
#define HEPU_SYS_DRV_STATE    8u
#define HEPU_SYS_PART_MAX     4u
#define HEPU_SYS_LOG_MAX      4096u
#define HEPU_SYS_REG_MAX      64u
#define HEPU_SYS_REG_KEY      48u
#define HEPU_SYS_REG_VAL      96u
#define HEPU_SYS_ASSOC_MAX    16u
#define HEPU_SYS_VOLUME_MAX   24u

typedef struct {
    uint8_t  bus;
    uint8_t  dev;
    uint8_t  func;
    uint8_t  cls;          /* PCI class code 高 8 位（0x03=display 等） */
    uint16_t vendor;
    uint16_t device;
} hepu_sys_pci_t;

typedef struct {
    char name[HEPU_SYS_DRV_NAME];
    char category[HEPU_SYS_DRV_CAT];
    char state[HEPU_SYS_DRV_STATE];
} hepu_sys_drv_t;

typedef struct {
    uint32_t abi;
    uint32_t size;
    uint32_t pci_count;
    hepu_sys_pci_t pci[HEPU_SYS_PCI_MAX];
    uint32_t driver_count;     /* drv_get_count() */
    uint32_t driver_active;    /* drv_get_active_count() */
    uint32_t drivers_returned; /* drivers[] 中实际返回的条目数（<=32） */
    int32_t  usb_devices;      /* usb64_dev_count() */
    int32_t  usb_storage;      /* usb64_storage_present() */
    int32_t  usb_kbd;          /* usb64_kbd_available() */
    int32_t  usb_mouse;        /* usb64_mouse_available() */
    int32_t  storage_backend;  /* storage_hal_get_device(): 1=USB, 0=ATA/IDE */
    int32_t  storage_initialized;
    hepu_sys_drv_t drivers[HEPU_SYS_DRV_MAX];
} hepu_sys_devices_t;

typedef struct {
    uint32_t present;
    uint32_t type;             /* MBR 分区类型（0x83=Linux） */
    uint32_t lba_start;
    uint32_t sectors;
    int32_t  fs_ext2;
    int32_t  pad;
} hepu_sys_part_t;

typedef struct {
    uint32_t abi;
    uint32_t size;
    int32_t  storage_initialized;
    int32_t  storage_backend;  /* 1=USB, 0=ATA/IDE */
    uint32_t total_sectors;    /* 0 时回退为 MBR 末端估算 */
    uint32_t sector_size;
    int32_t  mbr_ok;           /* partition64_scan()==0 */
    int32_t  mbr_rc;
    int32_t  ext2_mounted;
    int32_t  fs_info_ok;
    uint64_t total_blocks;
    uint64_t free_blocks;
    uint64_t total_inodes;
    uint64_t free_inodes;
    uint32_t block_size;
    uint32_t groups;
    char     volume[HEPU_SYS_VOLUME_MAX];
    hepu_sys_part_t parts[HEPU_SYS_PART_MAX];
} hepu_sys_disk_t;

typedef struct {
    uint32_t abi;
    uint32_t size;
    uint32_t used;      /* klog64_used()：环形缓冲已用字节 */
    uint32_t length;    /* text 中实际快照字节数（不含 NUL） */
    char     text[HEPU_SYS_LOG_MAX];
} hepu_sys_log_t;

typedef struct {
    char key[HEPU_SYS_REG_KEY];
    char value[HEPU_SYS_REG_VAL];
} hepu_sys_reg_t;

typedef struct {
    uint32_t abi;
    uint32_t size;
    uint32_t count;
    uint32_t total;     /* reg64_count()，可能大于 count */
    hepu_sys_reg_t items[HEPU_SYS_REG_MAX];
} hepu_sys_registry_t;

typedef struct {
    char     ext[16];
    char     app[32];
    uint32_t overridden; /* 1=注册表 app.assoc.<ext> 覆盖默认值 */
    uint32_t pad;
} hepu_sys_assoc_t;

typedef struct {
    uint32_t abi;
    uint32_t size;
    uint32_t count;
    hepu_sys_assoc_t items[HEPU_SYS_ASSOC_MAX];
} hepu_sys_assoc_list_t;

typedef struct {
    uint32_t abi;
    uint32_t size;
    int32_t  year;
    int32_t  month;
    int32_t  day;
    int32_t  weekday;        /* 1=Sunday .. 7=Saturday */
    int32_t  hour;
    int32_t  minute;
    int32_t  second;
    int32_t  utc_offset_min; /* 东区为正，例如 480=UTC+8 */
} hepu_sys_clock_t;

#endif /* HEPU_SYSTOOLS_H */