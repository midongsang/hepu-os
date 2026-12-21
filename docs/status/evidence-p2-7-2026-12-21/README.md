# P2-7 证据（2026-12-21）

对应整改项见 `docs/planning/EXTERNAL_REVIEW_REMEDIATION_2026-12-21.md` 第 7 条，执行结果见
`docs/status/P2_7_COMPILE_GUARDS_2026-12-21.md`。

| 文件 | 命令/场景 | 结果 |
|---|---|---|
| `build64.log` | `make -C kernel/arch/x86_64 -B -j4` | 全量构建成功；0 个 `implicit declaration of function`，0 error |
| `guards.txt` | 构建摘要 + `check_boot_layout.py` + `check_syscall_unique.py` + 撞号/隐式声明负向验证 | 无未定义符号、布局 OK、清单 173+125 唯一；负向测试均 RC=1 |
| `build32.log` | `make -j2` | 32 位内核构建成功 |
| `kunit32.log` | `python3 tools/ci/kunit32.py build_v250/kernel.elf /tmp/kunit32_p27.log --timeout 90` | 56 套件 / 629 通过 / 0 失败 / 6 跳过，`[KTEST] RESULT: ALL PASS` |
| `kunit_overflow_host.txt` | 宿主桩编译 `kernel/kunit/kunit.c`，注入超过 64 套件后 `kunit_run_all()` | `KUNIT_OVERFLOW_RET=-1` |
| `audit_ui_layout.txt` | `python3 tools/audit_ui_layout.py` | `AUDIT: PASS (0 error, 0 warning)` |
| `build_image.log` | `HEPU_IMG=/tmp/p27_single.img HEPU_BUILD_DIR=/tmp/p27_build bash tools/make_single_img64.sh` | 镜像生成成功（256M） |
| `qemu_smoke64.log` | `python3 tools/ci/qemu_smoke.py /tmp/p27_single.img ... --timeout 90` | `SMOKE PASS`，见到桌面启动标记 |
| `p1_5_smoke.log` | `python3 tools/ci/p1_5_timezone_smoke.py /tmp/p27_single.img` | `P1-5 TIMEZONE SMOKE: PASS` |
| `ci_success.txt` / `ci_run_summary.json` | GitHub Actions run `50778350217`（head `08f31d5`） | `completed/success`；16 个步骤全部 success，0 跳过 |

说明：

- `guards.txt` 中的撞号负向验证是把仓库检查头临时复制到 `/tmp` 并故意改出一项重复，
  编译 `syscall64_full.c` 副本触发 `-Werror=override-init`；隐式声明负向验证使用临时
  测试文件。两者均不修改仓库源码。
- 在线 CI 结果来自 GitHub API 实际查询的 run `50778350217`，未伪造。