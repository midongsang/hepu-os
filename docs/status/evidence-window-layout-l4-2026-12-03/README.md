# L4 窗口布局迁移证据（2026-12-03）

Task Manager 与 Editor 从“按窗口宽度缩放”迁移到“UI DPI 固定、窗口宽度只提供空间”的验收记录。

## 范围

- Task Manager：默认 680×480、最小 560×360、最大化三档。表格列由 `m_table_geom()` 统一计算，表头、数据行、竖线共用列矩形；窗口宽度 `<600 DIP` 时折叠 PRIO/CORE/TIME。
- Editor：默认 820×560、最小 600×400、宽 1102×560 三档。`ed_u()` 只跟 UI DPI 走，窗口宽度只改变可见字符列数；gutter、行高、字号不随窗口缩放。
- 二者均从 `hs_window_create_app()` 创建，串口输出各自的最小尺寸。

## 结果

| 项 | 结果 |
|---|---|
| 32 位构建 | PASS，`build_v250/hepu-kernel.bin` 3.9M |
| 64 位构建 | PASS，`build_x86_64/hepu-kernel64.bin` 1.3M |
| 统一门禁 | `[7/7] GATE: PASS`，`GATE_RC=0` |
| 主机测试 | `通过 20 / 失败 3`，与迁移前相同；`hs_ui` 38 项断言全部通过 |
| 运行时 | 64 位 QEMU 1920×1080，UI 100%，通过桌面右键菜单和 Dock 打开两个应用 |

三个主机测试失败为既有问题，不在本轮改动范围：`uaccess` 缺 `vmm64_cow_break`、`fsck` 的 `check_inode` 参数不足、`utf8` 源文件不存在。

## 截图

| 文件 | 场景 | 观察点 |
|---|---|---|
| `task-64-default.png` | Task Manager 680×480 | 八列全部可见，PID/NAME/CPU/MEM/PRIO/CORE/TIME/STATE 表头与行对齐，列宽铺满内容区 |
| `task-64-compact.png` | 拖右边缘到最小 560 宽 | PRIO/CORE/TIME 折叠，只保留 PID/NAME/CPU/MEM/STATE；窗口停在 560，未继续缩小 |
| `task-64-maximized.png` | 点最大化 | 1920 宽铺满工作区，列随宽度展开，字号不变 |
| `editor-64-default.png` | Editor 820×560 | gutter、行号、正文、光标基线一致 |
| `editor-64-wide.png` | 拖右边缘到 1102 宽 | 字号、行高、gutter 不变，只增加右侧空白 |
| `editor-64-min.png` | 拖右边缘到最小 600 宽 | 窗口停在 600；短行完整显示，行号与正文不错位 |

## 串口

```text
[WM] create Task Manager 680x480
[WM] layout Task Manager min=560x360
[WM] create Editor 820x560
[WM] layout Editor min=600x400
```

## 复现命令

```bash
make -j2
make -C kernel/arch/x86_64 -j2
bash tools/host-tests/run_host_tests.sh
bash tools/gate.sh
```

QEMU 取证使用 `/tmp/hepu_ui32_new.img`：64 位内核写入 LBA2000，配置扇区 LBA33 第 5 字节为 `1`（64 位启动）。启动后右键桌面空白处，在菜单中选 Task Manager；Editor 从底部 Dock 信封图标打开。
