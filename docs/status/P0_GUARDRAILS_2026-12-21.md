---
title: "P0 整改执行结果：引导布局护栏与 32 位测试基线（2026-12-21）"
status: active
updated: 2026-12-21
owner: status
---
# P0 整改执行结果：引导布局护栏与 32 位测试基线（2026-12-21）

来源：`docs/planning/EXTERNAL_REVIEW_REMEDIATION_2026-12-21.md` 第一批 P0。
证据目录：`docs/status/evidence-p0-2026-12-21/`。

## P0-2 已先落盘

G1 会话恢复修复、最小 `hepu-rm`、hpdesk 外部应用入口与证据已提交为 `6c2a23f`；
外部评估复查与整改路线为 `adf5127`。

## P0-1 引导布局单一真源 + 内核体积/魔数护栏

- 新增 `tools/boot_layout.env` 作为 HDD/CD 布局唯一真源，`tools/check_boot_layout.py`
  校验 Stage2 硬编码常量、64 位加载区不压 32 位内核、打包脚本使用真源、内核不超过
  `44 × 32 KiB = 1,441,792 B` 且首块具备入口魔数 `bf 02 b0 ad 2b`。
- `make_single_img64.sh`、`make_hybrid_img.sh`、`build_hybrid_iso.py` 接入校验；
  Stage2 在拷贝首块后检查内核签名，不匹配直接打印错误并停住。
- 修复 CD 启动链：El Torito `boot_load_size` 按 Stage2 实际大小从 32 改为 64；
  CD 模式跳过硬盘专用 LBA32/LBA33 配置读取（部分 SeaBIOS 的 CD INT13 失败路径会
  破坏段寄存器/栈）；`build_hybrid_iso.py` 按 ISO 2048B 扇区写内核（原来误乘 512）。
- 顺带发现并修复 hybrid 镜像的 ESP 布局冲突：原 `ESP_START_MB=2` 会覆盖从
  LBA1800 加载的 64 位内核尾部和 LBA4700 的 32 位内核；改为 `ESP_START_MB=6`，
  并在 `make_hybrid_img.sh` 与 `check_boot_layout.py` 增加 ESP/ext2/内核区不重叠断言。
- 本地结果（完整日志见证据目录）：
  - 布局校验：内核 1,374,528 / 1,441,792 B（95.33%），余量 67,264 B。
  - 单盘镜像：启动到 64 位内核、ext2 挂载并进入桌面初始化；清零 LBA1800 首扇区后
    Stage2 正确报 `bad kernel signature` 拦截。
  - hybrid 硬盘镜像：修复 ESP 覆盖后，BIOS 路径启动到
    `[DESKTOP64] Desktop running with mouse support` / `[BOOT] desktop_frame1`。
  - ISO CD 路径：El Torito 完整加载 Stage2 并进入 64 位内核；ISO 未内置 ext2，
    因此打印 `[EXT2_64] ERROR: No ext2 filesystem found` 后继续驱动/网络初始化，
    只算引导链验证，不算桌面验收。

## P0-3 32 位 KUnit 修绿 + CI 接线

- `kernel/include/constants.h` 不再重复定义过期 `SYS_MAX`，统一引用 `syscall.h`（259）；
  修复 `kunit_syscall.c` 的过期断言与 `kunit_syscall_deep.c` 等文件中的恒真断言。
- `kunit_fs.c` 新增跨块目录遍历用例 `test_ext2_dir_walk_over_64`（70 个有效目录项、
  跳过 `.`/`..`、回调提前停止）。
- 新增 `tools/ci/kunit32.py`：headless 启动 32 位内核并严格匹配 `[KTEST] RESULT: ALL PASS`，
  同时拦截 `KUNIT-FAIL` / 非零失败计数。`.github/workflows/ci.yml` 增加 `gcc-multilib`、
  布局校验、32 位内核构建、32 位 KUnit 步骤，并去掉 `make -C user ... || true`。
- 本地复测：`make -j2` 成功；32 位 KUnit 56 套件、629 通过、0 失败、6 跳过、
  `[KTEST] RESULT: ALL PASS`。
- 限制：CI 尚未在 GitHub Actions 上实际跑过一次；P0-3 只接 32 位 KUnit，64 位套件扩容
  与 `qemu_smoke.py` 的 KUNIT-FAIL 判定按原计划留到后续批次。

## 证据日志曾被忽略的更正

`docs/status/evidence-m5-xash-2026-12-21/serial_xash_de_dust_2g.log` 本地存在（109,690 B），
但此前被 `.gitignore` 的 `*.log` 规则忽略，`git ls-files` 无记录；原复查计划把它写成
「已在仓库」不准确。本轮已 `git add -f` 纳入版本库，并以 `check_docs.py` 的引用检查兜底。