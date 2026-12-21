# S1-1 匿名 VMA + 按需分页证据（2026-12-21）

对应路线见 `docs/planning/NEXT_ROUTE_2026-12-20.md` S1，执行结果见
`docs/status/S1_1_ANON_VMA_LAZY_PAGING_2026-12-21.md`。

| 文件 | 命令/场景 | 结果 |
|---|---|---|
| `build64.log` | `make -C kernel/arch/x86_64 -B -j4` | 64 位内核全量清洁构建成功；0 error，0 implicit declaration；与修复后增量构建产物的 sha256 一致 |
| `build32.log` | `make -B -j2` | 32 位内核全量构建成功 |
| `kunit32.log` / `kunit32_stdout.log` | `python3 tools/ci/kunit32.py build_v250/kernel.elf … --timeout 90` | `KUNIT32: PASS`，56 套件 / 629 通过 / 0 失败 / 6 跳过，`[KTEST] RESULT: ALL PASS` |
| `guards.txt` | 构建摘要、`check_boot_layout.py`、`check_syscall_unique.py`、`nm` | 布局 OK：1,381,504/1,441,792 字节（95.82%），余量 60,288；无未定义符号；系统调用守卫 OK |
| `build_image.log` | `HEPU_IMG=/tmp/mm_fix.img HEPU_BUILD_DIR=/tmp/mm_fix_build bash tools/make_single_img64.sh` | 64 位 256M 单盘镜像生成成功 |
| `gate64_up.out` / `swap_test_ok.txt` | `gate64.py --mode shell --smp 1 --img /tmp/mm_fix.img`；提取 `serial-full.txt` 中 `[SWAP]` 通过项 | `GATE64-SHELL smp=1: PASS`；`[SWAP] RESULT: PASS`，含 `big mapping slots released = 0 (want 0)` |
| `gate64_smp2.out` | `gate64.py --mode shell --smp 2 --img /tmp/mm_fix.img` | `GATE64-SHELL smp=2: PASS` |
| `gate64_desktop.out` | `gate64.py --mode desktop --smp 1 --img /tmp/mm_fix.img` | `GATE64-DESKTOP smp=1: PASS` |
| `qemu_smoke64.out` | `python3 tools/ci/qemu_smoke.py /tmp/mm_fix.img … --timeout 120` | `SMOKE PASS`，见到 `[DESKTOP64] Hepu Desktop started via desk_registry` |
| `p1_5_smoke.log` | `python3 tools/ci/p1_5_timezone_smoke.py /tmp/mm_fix.img` | `P1-5 TIMEZONE SMOKE: PASS` |
| `ci_success.txt` / `ci_run_summary.json` | GitHub Actions run `50814052651`（head `9e98fe0`） | `completed/success`；15 个步骤全部 success |

说明：

- 所有门禁均基于最终源码构建的 `/tmp/mm_fix.img`；清洁重建的 64 位内核二进制 sha256 为
  `c0db90ea3cb0bb545bb264dd47282cf16e21459cb86234f034a25f74f118dae1`，与门禁所用镜像内核一致。
- 本轮未做优化前后内存占用实测对比；`swap_test` 的 fork/swapped 子进程回收同时验证了
  `child_pml4` 取出顺序修复（修复前 `big mapping slots released = 4 (want 0)`）。
