# 窗口布局系统 L1–L3 取证（2026-12-03）

本轮对应 `docs/planning/WINDOW_LAYOUT_ROADMAP_2026-12-03.md` 的 P0：

- L1：`hs_ui` 增加尺寸分级、min/max、纵向 flex、折叠、滚动偏移、隐藏与命中过滤。
- L2：应用窗口策略表（默认/最小尺寸、全屏能力位），窗口创建与缩放统一读取。
- L3：Settings 内容几何与色板、Files 树/列表分栏改为布局树驱动。

## 环境

- QEMU `qemu-system-x86_64`，无 KVM，TCG；屏幕 1920×1080。
- 32 位与 64 位内核为同一工作区构建产物。
- 取证镜像 `/tmp/hepu_ui32_new.img`：32 位内核 LBA4700，64 位内核 LBA2000；LBA33 第 4 字节 `2` 选 32 位、`1` 选 64 位。
- UI 缩放 100%。

## 截图

| 文件 | 内容 | 应看到 |
| --- | --- | --- |
| `settings-32-default.png` | 32 位 Settings，600×560 | 左栏贴左，右侧卡片铺满，8 个色板等距铺满 Appearance 卡 |
| `settings-64-default.png` | 64 位 Settings，600×560 | 与 32 位一致；串口有布局与命中自检 |
| `settings-64-swatch-hit.png` | 64 位点击第 2 个色板后 | 强调色变珊瑚色，选中圈同步落到第 2 个色板 |
| `settings-64-maximized.png` | 64 位点击最大化按钮后 | 窗口铺满 1920 宽，卡片随之变宽、色板间距按新宽度重算，字号不变 |
| `settings-64-min-width.png` | 64 位拖拽右边缘到 480 宽 | 宽度停在策略下限 480；内容按 320 宽重排，字号不变 |
| `settings-64-min-height.png` | 64 位拖拽右下角到 440 高 | 高度停在策略下限 440；纵向空间收紧，字号不变 |
| `files-64-default.png` | 64 位 Files，780×500 | 左树固定 140，右列表占满剩余宽，滚动条贴右边界 |

## 计算值（100% 缩放）

- Settings 默认 600 宽：`content_w = 600 - 160 = 440`；色板步长 `(440 - 32) / 7 = 58`，首中心 `x=826`，末中心 `x=1232`。
- Settings 最小 480 宽：`content_w = 480 - 160 = 320`；步长 `(320 - 32) / 7 ≈ 38`，8 个色板仍全部可见。
- Settings 最大化 1920 宽：`content_w = 1920 - 160 = 1760`；步长 `(1760 - 32) / 7 ≈ 247`，首中心约 `x=166`，末中心约 `x=1895`。
- 两档下正文字号均为 16px 标签 / 12px 正文，未随窗口宽度变化。
- 点击坐标 `(890, 374)` 落在默认布局第 2 个色板（中心 884），命中索引与绘制索引一致。
- Files：树宽 140，间距 8，列表宽度 = 窗口宽 − 12 − 140 − 8；树与列表的绘制、行命中、列头命中共用同一组矩形。

## 自检与门禁

- `serial-layout.txt`：64 位串口中的 `[WM] layout Settings min=480x440`、`[HSUI] nav hit selftest PASS items=0x8`、`[HSUI] swatch hit selftest PASS items=0x8`。
- `gate.log`：`bash tools/gate.sh` 最终完整运行 `[7/7] GATE: PASS`（`GATE_DONE rc=0`）。此前一次运行在第 4 步 `p3-security/s3_normal_user_denied`（IDE `wait_ready` 连续失败）与第 6 步 64 位 shell 输入重复字符 `exiit` 上失败，重跑后两项均通过，判断为既有测试夹具时序 flake，非本轮布局回归。
- `host-tests.log`：`通过 20 / 失败 3`；`hs_ui` 为 `checks=38 fail=0`。三个失败为既有问题：`uaccess` 链接缺 `vmm64_cow_break`、`fsck` 的 `check_inode` 参数过少、`utf8` 源文件不存在。`tools/gate.sh` 不覆盖这三项。

## 复现

```sh
make -j2
make -C kernel/arch/x86_64 -j2
bash tools/host-tests/run_host_tests.sh
bash tools/gate.sh
```

QEMU 截图使用 `tools/gui_test.py` 的 QMP 绝对坐标；1920×1080 下映射为
`value_x=int(px*32767/1919)`、`value_y=int(py*32767/1079)`。`Guest.click()` 自带的
`x*32` / `y*32768/768` 在该分辨率下会偏移，不能直接复用。
