/* ============================================================================
 * 32 位驱动注册表回填（仅 i386 构建编入；64 位走 arch/x86_64/drv_register64.c）。
 *
 * 背景: 共享驱动框架 driver_framework.c 32/64 共用，但 32 位启动路径原先
 * 从没调过 drv_init/drv_register，drv_mgr.count 恒 0，Settings System 页
 * "驱动 N 条" 因此显示 0。这里在 32 位各子系统探测完成后，按真实初始化/
 * 在位情况回填注册表：
 *   - 启动路径无条件初始化的子系统（PIT/RTC/键盘/鼠标/PCI/IDE）无条件登记；
 *   - 网卡/USB/声卡按 PCI 枚举 / USB 设备数 / 音频类探测结果条件登记，
 *     不在位的设备不塞条目。
 * ========================================================================== */

#include <stdint.h>
#include "../../shared/drivers/driver_framework.h"

extern int  pci_device_count;
extern int  pci_find_device(uint16_t vendor, uint16_t device);
extern int  pci_find_by_class(uint8_t base_class, uint8_t sub_class);
extern int  usb_device_count(void);

static drv_desc_t desc_pit = {
    "PIT", DRV_CATEGORY_TIMER, "8253/8254 PIT", "System timer",
    {0}, 0, DRV_STATE_ACTIVE, -1
};
static drv_desc_t desc_rtc = {
    "RTC", DRV_CATEGORY_RTC, "CMOS RTC", "Real-time clock",
    {0}, 0, DRV_STATE_ACTIVE, -1
};
static drv_desc_t desc_kbd = {
    "PS/2 Keyboard", DRV_CATEGORY_INPUT, "8042 PS/2", "Keyboard",
    {0}, 0, DRV_STATE_ACTIVE, -1
};
static drv_desc_t desc_mouse = {
    "PS/2 Mouse", DRV_CATEGORY_INPUT, "8042 PS/2", "Mouse",
    {0}, 0, DRV_STATE_ACTIVE, -1
};
static drv_desc_t desc_pci = {
    "PCI Bus", DRV_CATEGORY_BUS, "PCI", "PCI host bus",
    {0}, 0, DRV_STATE_ACTIVE, -1
};
static drv_desc_t desc_ide = {
    "IDE", DRV_CATEGORY_STORAGE, "PATA/IDE", "Storage disk",
    {0}, 0, DRV_STATE_ACTIVE, -1
};
static drv_desc_t desc_e1000 = {
    "E1000", DRV_CATEGORY_NETWORK, "Intel 82540EM", "Gigabit Ethernet",
    {0}, 0, DRV_STATE_ACTIVE, -1
};
static drv_desc_t desc_rtl = {
    "RTL8139", DRV_CATEGORY_NETWORK, "Realtek 8139", "Fast Ethernet",
    {0}, 0, DRV_STATE_ACTIVE, -1
};
static drv_desc_t desc_usb = {
    "USB", DRV_CATEGORY_USB, "UHCI/XHCI", "USB host controller",
    {0}, 0, DRV_STATE_ACTIVE, -1
};
static drv_desc_t desc_ac97 = {
    "AC97", DRV_CATEGORY_AUDIO, "AC'97", "Audio codec",
    {0}, 0, DRV_STATE_ACTIVE, -1
};

void drv_register_all32(void)
{
    drv_init();

    /* 启动路径无条件初始化的子系统 */
    drv_register(&desc_pit);
    drv_register(&desc_rtc);
    drv_register(&desc_kbd);
    drv_register(&desc_mouse);
    if (pci_device_count > 0) drv_register(&desc_pci);
    drv_register(&desc_ide);

    /* 网卡：只登记 PCI 总线上真实在位的型号（与 64 位 drv_register64 同口径） */
    if (pci_find_device(0x8086, 0x100E) >= 0 ||
        pci_find_device(0x8086, 0x100F) >= 0 ||
        pci_find_device(0x8086, 0x1000) >= 0) {
        drv_register(&desc_e1000);
    } else if (pci_find_device(0x10EC, 0x8139) >= 0) {
        drv_register(&desc_rtl);
    }

    /* USB 主机：有枚举到的设备才登记 */
    if (usb_device_count() > 0) drv_register(&desc_usb);

    /* 声卡：PCI 多媒体音频类在位才登记（不重复跑 ac97_detect 的初始化路径） */
    if (pci_find_by_class(0x04, 0x01) >= 0) drv_register(&desc_ac97);
}
