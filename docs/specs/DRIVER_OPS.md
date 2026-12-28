---
title: 赫普OS 驱动操作接口（DRIVER_OPS）
status: active
sys_version: 0.69.1
updated: 2026-12-28
owner: specs
source_of_truth: kernel/shared/drivers/driver_framework.h + driver_framework.c、kernel/arch/x86_64/drv_register64.c、kernel/arch/x86_64/drv_mgr64.c、kernel/arch/x86_64/storage_hal64.c
---

# 驱动操作接口（DRIVER_OPS）

> 2026-12-28 按源码重写。旧版把 `read/write` 写成 "lba, buffer, count*512"、把设备类型固定为 "IDE/AHCI/NVMe"、并漏掉 `ioctl/irq_handler` 等字段；实际接口如下。
> 存储/网络/输入等驱动通过 `drv_desc_t` + `drv_ops_t` 注册到共享驱动框架，`storage_hal64.c` 等上层经 ops 调用。

## 1. 驱动描述符与操作集（`kernel/shared/drivers/driver_framework.h`）

```c
typedef struct {
    int  (*init)(void *dev);
    int  (*probe)(void *dev);
    int  (*remove)(void *dev);
    int  (*suspend)(void *dev);
    int  (*resume)(void *dev);
    int  (*ioctl)(void *dev, int cmd, void *arg);
    int  (*read)(void *dev, uint64_t offset, void *buf, uint32_t size);
    int  (*write)(void *dev, uint64_t offset, const void *buf, uint32_t size);
    void (*irq_handler)(void *dev);
} drv_ops_t;

typedef struct {
    const char    *name;
    drv_category_t category;   /* STORAGE/NETWORK/INPUT/DISPLAY/AUDIO/USB/SENSOR/CAMERA/TIMER/RTC/INTERRUPT/BUS/OTHER */
    const char    *chipset;
    const char    *description;
    drv_ops_t      ops;
    void          *private_data;
    drv_state_t    state;      /* UNLOADED/LOADED/PROBED/ACTIVE/SUSPENDED/ERROR */
    int            id;
} drv_desc_t;
```

- `read/write` 的 `offset`/`size` 是**字节语义**：存储 HAL 调 `ops.read(private_data, lba, buffer, count * 512)`，由驱动包装换算扇区（如 `drv_register64.c` 的 `ide_drv_read` 做 `count = (size + 511) / 512` 后调 `ide64_read_sectors`）。
- `drv_ops_t` 任一回调可为 `NULL`（调用方先判空）。
- 框架表上限 `DRV_MAX_COUNT = 64`。

### 驱动管理器 API（`driver_framework.c`，`drv_manager_t`）

`drv_init()`、`drv_register(desc)`、`drv_unregister(id)`、`drv_probe(id, dev)`、`drv_get(id)`、`drv_find_by_name(name)`、`drv_list_by_category(cat, descs, max)`、`drv_get_all(descs, max)`、`drv_get_count()`、`drv_get_active_count()`、`drv_suspend_all()`、`drv_resume_all()`、`drv_print_list()`。

- 64 位内置驱动描述符在 `kernel/arch/x86_64/drv_register64.c`（`drv_register64.c` 当前注册 10 项：IDE、RTC、PIT、PS/2 Keyboard、PS/2 Mouse、PCI、RTL8139、E1000、USB、AHCI；`drv_register64.c` + `drv_mgr64.c` + `driver_framework.c` 均编入 64 位内核，`kernel_main_64.c:399` 调 `drv_init()`）。
- 32 位注册表回填在 `kernel/arch/x86/drv_register32.c` / `driver_manager.c`。
- 在线驱动更新（drvupd）相关入口目前在未提交 WIP 中，不属于本提交态契约。

## 2. 存储 HAL（`kernel/arch/x86_64/storage_hal64.c`）

- `storage_hal_init()`：初始化后按 `drv_find_by_name("IDE")` 绑定驱动 id；找不到时标记初始化并走直调 `ide64_*` 的兜底路径。
- 设备选择：`storage_hal_set_device(int sel)` / `storage_hal_get_device()`；`sel` 当前含义 **0 = IDE（默认），1 = USB Mass Storage（BOT）**（`V0.13.36`）。切换设备会 `blk_cache_flush()` 清空全部块缓存，避免跨盘同 LBA 脏缓存。
- 原始读写 `storage_hal_raw_read/write(lba, count, buffer)`：
  1. `sel==1` → `usb_storage_read/write_sectors`；
  2. 否则若 `g_ahci_root` 打开（`storage_hal_set_ahci_root(1)`，仅探测到含根分区魔数的 AHCI 盘时）且 `ahci64_disk_present()` → `ahci64_read/write_disk`；
  3. 否则经 `drv_get(storage_dev.driver_id)->ops.read/write`；
  4. 兜底直调 `ide64_read/write_sectors`。
- 带缓存读写 `storage_hal_read/write(lba, count, buffer)` 走 `blk_cache64.c`（256 × 512B 写穿 LRU）；上层文件系统应只用这一对。
- `storage_hal_get_info(&total_sectors, &sector_size)` / `storage_hal_is_initialized()`。

## 3. 约束

- ops 回调必须可重入；中断上下文不得阻塞。
- 新驱动注册后必须经 `storage_hal64.c` 统一层（缓存 + 设备选择 + AHCI/USB 分支）访问，不得绕过 `blk_cache` 读写块设备。
- 改动 `driver_framework.h` 结构体字段或 `storage_hal_*` 语义时同步本文件；系统调用号表变更同步 `docs/specs/SYSCALL_ABI.md`（由 `tools/gen_syscall_doc.py` 生成）。