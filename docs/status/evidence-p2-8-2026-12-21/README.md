# P2-8 证据（2026-12-21）

对应整改项见 `docs/planning/EXTERNAL_REVIEW_REMEDIATION_2026-12-21.md` 第 8 条，执行结果见
`docs/status/P2_8_RENDER_SPLIT_2026-12-21.md`。

| 文件 | 命令/场景 | 结果 |
|---|---|---|
| `func_lines.txt` | 对比 `HEAD`（`fc58151`）与 P2-8 工作树的函数行数 | `hpdesk_render_inner` 388→38；`hpdesk_render` 152→18；`hs_window_render_all` 310→94；新增 helper 均 ≤ 90 行 |
| `build64.log` | `make -C kernel/arch/x86_64 -B -j4` | 全量构建成功；0 error，0 个 `implicit declaration` |
| `build32.log` | `make -B -j2` | 32 位内核全量构建成功 |
| `guards.txt` | 构建摘要 + `check_boot_layout.py` | 无未定义符号；布局 OK：1,377,280/1,441,792 字节（95.53%），余量 64,512 |
| `kunit32.log` / `kunit32_stdout.log` | `python3 tools/ci/kunit32.py build_v250/kernel.elf /tmp/kunit32_p28_final.log --timeout 90` | `KUNIT32: PASS`，56 套件 / 629 通过 / 0 失败 / 6 跳过，`[KTEST] RESULT: ALL PASS` |
| `build_image.log` | `HEPU_IMG=/tmp/p28_single.img HEPU_BUILD_DIR=/tmp/p28_build bash tools/make_single_img64.sh` | 镜像生成成功（256M） |
| `qemu_smoke64.log` / `qemu_smoke64_stdout.log` | `python3 tools/ci/qemu_smoke.py /tmp/p28_single.img ... --timeout 90` | `SMOKE PASS`，见到桌面启动标记 |
| `p1_5_smoke.log` | `python3 tools/ci/p1_5_timezone_smoke.py /tmp/p28_single.img` | `P1-5 TIMEZONE SMOKE: PASS` |
| `desktop_1024x768.png` | 最终镜像启动 → 锁屏单击 → 桌面（QMP `screendump`） | 截图为 1024×768；顶栏、时间/天气胶囊、Settings 窗口、天气卡、Dock 均可见 |
| `ci_success.txt` / `ci_run_summary.json` | GitHub Actions run `50785146411`（head `15c814f`） | `completed/success`；14 个功能步骤 + 收尾步骤全部 success，0 跳过 |

说明：

- 本轮为纯代码搬移（按阶段/窗口区抽出 helper，不改调用顺序与条件），未做拆分前后二进制逐像素 diff；
  截图用于确认最终桌面绘制无缺失，不冒充逐像素对比。
- `func_lines.txt` 中 `hpdesk_render`（拆分前）与 `hs_render_profile_accumulate`（拆分后）两行
  因括号扫描器遇到旧代码注释未自动闭合，按签名/结束行人工核对为 11642–11793（152 行）与
  11849–11912（64 行）。