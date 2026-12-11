# M70-7c ESP HEPBOOT.CFG 显示请求可视化与清除（2026-12-11）

状态：已验证，未发版，版本仍为 `0.69.0`。

## 改动

- `kernel/shared/desktop/hpdesk.c`
  - 新增 `hs_display_cfg_req_read()`：从 ESP 的 `HEPBOOT.CFG` 解析 `resolution=WxH`；
  - 新增 `hs_display_cfg_clear()`：逐行删掉 `resolution=`，保留 `timeout/default/kernel_arch/cmdline`；
  - Display 页先读 LBA32 `HPDM`，没有再读 `HEPBOOT.CFG`；两者都显示
    `Saved request: WxH` 与 `Clear`，用 `g_disp_req_src` 区分清除目标；
  - 清除后串口打印 `[DISPLAY] HEPBOOT.CFG resolution cleared (N bytes)`。

## 实测

- 预置 `HEPBOOT.CFG`：`timeout=3/default=0/kernel_arch=64/cmdline=/resolution=1280x1024`；
- UEFI 冷启动进入 1280×1024 桌面，Settings → Display 显示
  `Saved request: 1280x1024` 与 `Clear`；
- 点击 Clear 后该行消失，显示 `Saved request cleared; auto next boot.`；
- 串口：`[FAT32] write HEPBOOT CFG len=44 (was 65) ok`、
  `[DISPLAY] HEPBOOT.CFG resolution cleared (44 bytes)`；原始文件 65 字节，
  剩余 44 字节为 4 行原配置，`resolution=` 已删除。

截图：`shots/display_saved_request.png`、`shots/display_cleared.png`。
串口：`raw/uefi_serial.txt`。

## 边界

- UEFI 测试用 `snapshot=on`，清除写只作用于本次快照，不回写测试镜像；
  真实机器上会写回 ESP。
- legacy 无 ESP 的 LBA32 `HPDM` 路径保持原逻辑，未在本轮重测。
