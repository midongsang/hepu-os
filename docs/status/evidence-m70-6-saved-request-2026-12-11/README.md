---
title: evidence-m70-6-saved-request-2026-12-11
status: active
sys_version: 0.69.1
updated: 2026-12-11
owner: status
source_of_truth: null
supersedes: null
---

# M70-6：显示请求可视化与清除

## 问题

legacy 单镜像没有 ESP，Settings 选择的分辨率会写 LBA32 的 `HPDM` 请求扇区，
stage2 下次启动优先试设。这个请求是持久的，会一直压过 EDID 首选与自动挑最佳；
此前 UI 只提示“已保存，重启生效”，没有地方看到它、也没有地方撤销。

## 改法

- `kernel/arch/x86_64/hs_fat32.c` 新增：
  - `hs_boot_req_read(&w,&h)`：先 `f_find_esp()`，有 ESP 直接返回（GPT 的 LBA32
    是分区项数组，不能读）；否则读 LBA32，校验 `HPDM`、宽高范围后返回。
  - `hs_boot_req_clear()`：同样只对无 ESP 的单镜像生效，整扇区写 0，stage2
    的 `load_display_req` 校验失败后自然回落到 EDID/偏好表。
- `kernel/shared/desktop/hpdesk.c` Display 页：读到请求时在分辨率按钮下显示
  `Saved request: 1280x1024` 和 `Clear` 按钮；点击清除后提示
  `Saved request cleared; auto next boot.`，并立即重绘让该行消失。
- 清除按钮的命中测试放在分辨率格点击之前，避免落在同一 `g_disp_res_btn_y` 区域时
  被误判成档位点击。

## 实测（std，1920×1080，legacy 64 位）

1. 镜像 LBA32 预置 `HPDM` + 1280×1024，启动后 Settings Display 显示
   `Saved request: 1280x1024`，见 `shots/display_saved_request.png`。
2. 点 `Clear` 后该行消失，提示 `Saved request cleared; auto next boot.`，
   见 `shots/display_cleared.png`；镜像 LBA32 前 16 字节全 0。
3. 重启后串口不再出现请求命中行，只有 `[M70] edid picked=0400x0300x0018`
   （EDID 1024×768×24），说明已回到“EDID 首选 → 偏好表”的自动路径；
   记录见 `raw_boot_after_clear.txt`。
4. `gate64` 同镜像 PASS（shell UP/SMP2 + desktop SMP2）；32 位镜像启动到
   1920×1080 桌面正常。

## 边界

- 只对 64 位 legacy 单镜像（无 ESP）生效；UEFI 混合盘的 LBA32 属于 GPT，
  读写都被跳过，显示页不会出现该行。
- ESP 场景的持久选择仍走 `HEPBOOT.CFG`，本次未加“清除 resolution 行”的入口。
- 该改动在 `0.69.0` 发布之后提交，未包含在 `v0.69.0` 资产里；随下一个版本发布。
