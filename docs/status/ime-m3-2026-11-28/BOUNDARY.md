# M3 候选条边界与鼠标命中（2026-11-29）

状态：PASS。证据来自干净镜像（`kernel64.bin=1,263,312B`，无临时串口调试代码）的 QEMU/TCG 运行，不是真机验证。

## 1. 环境与夹具

- QEMU/TCG，1024MB，2 vCPU，`snapshot=on`，无 NIC，1920×1080，100% 缩放。
- 打开 Editor 后点标题栏最大化按钮，使其铺满桌面内容区。
- 在编辑行输入 51 个 `w`，把光标推到 x≈1620；再输入 `ni` 进入组合。
- 候选条由 `tools/regress/ime_m3_boundary_probe.sh` 识别并断言；鼠标点击位置为候选条 `(x+12, y+40)`。
- 提交前后的编辑行区域做像素差分，断言新增的“你好”确实绘制到屏幕上；该断言不依赖串口日志。

## 2. 结果

| 场景 | 候选条坐标 | 断言 |
|---|---|---|
| 右侧边界 | `x=1350, y=193, w=558, h=60`，right=1908，bottom=253 | `PASS`：右边距 12px，候选条在屏幕 8px 边距内 |
| 底部边界（末行） | `x=1350, y=865, w=558, h=60`，right=1908，bottom=925 | `PASS`：候选条在屏幕 8px 边距内，位于末行上方 |

鼠标点击：

- 右侧：`(1362,233)` 命中第 1 候选；提交后编辑行末尾出现“你好”，差分 5,137 px。
- 底部：`(1362,905)` 命中第 1 候选；提交后编辑行末尾出现“你好”，差分 4,087 px。

截图：

![右侧候选条](17-right-bar.png)
![右侧点击提交](18-right-committed.png)
![底部候选条](19-bottom-bar.png)
![底部点击提交](20-bottom-committed.png)

## 3. 复跑

```bash
bash tools/regress/ime_m3_boundary_probe.sh /tmp/hepu-ime-boundary-clean
```

脚本依赖 `tools/regress/qmp_click.py`、`tools/regress/qmp_type.py`。输出目录保留 `01-right-bar.txt` / `03-bottom-bar.txt` 坐标和四张截图。

## 4. 边界

- 这是 QEMU 合成环境结果，不能写成真机已验证。
- 候选条底部场景验证的是“末行时光标上方仍完整可见、不越出屏幕”，不是候选条贴屏幕底边 8px。
- 51 个 `w` 是按当前 Editor 字体前进宽度校准的夹具；脚本注释记录了该假设。
