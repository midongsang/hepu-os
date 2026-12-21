# P0-1 / P0-3 证据（2026-12-21）

对应整改项见 `docs/planning/EXTERNAL_REVIEW_REMEDIATION_2026-12-21.md`，执行结果见
`docs/status/P0_GUARDRAILS_2026-12-21.md`。

| 文件 | 命令/场景 | 结果 |
|---|---|---|
| `boot_layout_check.txt` | `python3 tools/check_boot_layout.py --kernel build_x86_64/hepu-kernel64.bin` | 布局常量一致；64 位内核 1,374,528 / 1,441,792 B（95.33%），余量 67,264 B |
| `single_img_boot.log` | QEMU BIOS 启动 `/tmp/hepu_p0_layout.img`（`HEPU_IMG` 产物，15s 截断） | Stage2 选中 64 位、`Kernel loaded OK`、进入 64 位内核，ext2 挂载，进入用户态/桌面路径 |
| `bad_magic_boot.log` | 将 `/tmp/hepu_p0_layout.img` 的 LBA1800 首扇区清零后启动 | Stage2 打印 `ERROR: bad kernel signature (LBA/layout mismatch)` 并停住，未跳入内核 |
| `hybrid_hdd_boot.log` | QEMU BIOS 启动 `/tmp/hepu64_hybrid.img`（15s 截断） | Stage2 加载成功，64 位内核到达 `[DESKTOP64] Desktop running with mouse support` / `[BOOT] desktop_frame1` |
| `iso_cd_boot.log` | QEMU `-cdrom /tmp/hepu64.iso -boot d`（15s 截断） | El Torito 加载完整 Stage2，进入 64 位内核；因 ISO 未内置 ext2，打印 `[EXT2_64] ERROR: No ext2 filesystem found` 后继续驱动/网络初始化 |
| `kunit32.log` | `python3 tools/ci/kunit32.py build_v250/kernel.elf /tmp/kunit32_p0.log --timeout 90` | 56 套件 / 629 通过 / 0 失败 / 6 跳过，`[KTEST] RESULT: ALL PASS` |

说明：`iso_cd_boot.log` 只证明 CD-ROM 引导链与 64 位内核入口可达，不代表 ISO 具备完整桌面；
`build_hybrid_iso.py` 当前仅实现 El Torito CD 路径，不含 MBR 硬盘引导。hybrid 硬盘镜像由
`tools/make_hybrid_img.sh` 生成，日志中的桌面已启动来自该镜像的 BIOS 路径。