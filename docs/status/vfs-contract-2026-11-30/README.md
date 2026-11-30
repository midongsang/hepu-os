# 32 位 VFS ops 契约合并与门禁（2026-11-30）

## 结果

`fix/vfs-contract`（`d025f8c`）已合并到 `main`，合并提交 `9ce1d6b`，随后两个修复提交：

- `28c4f09` `fix(auth32): 角色跟随当前用户，普通用户不再沿用机主 role`
- `8eeeccb` `fix(regress): 带盘夹具注入 account.conf，p3-security 不再因账户缺失失败`

完整门禁 `tools/gate.sh` 结论 **GATE: PASS**：

- 32 位构建 0 error；64 位构建 0 error；
- `verify_p1p3.sh` 写阶段 + 读阶段 PASS；
- 带盘冒烟 `p3-security: passed=2 failed=0 skipped=0`；
- KUNIT 连续 3 次 `[KTEST] RESULT: ALL PASS`，`p3_skip=0`。

证据：

- `gate-2026-11-30.txt`：门禁完整输出；
- `smoke32-disk.txt`：带盘冒烟汇总（`ktest_result=PASS`、p3 2/2/0）；
- `verify-p1p3.txt`：VFS 写/读两阶段完整串口，含 `disk.rmdir_gone 6/9 PASS`。

## 合并时的三处冲突与取舍

1. `kernel/include/vfs.h`：保留主线的 `vfs_path_busy()`，同时加入分支的
   `vfs_read_kernel` / `vfs_write_kernel` / `vfs_op_read_user` /
   `vfs_op_write_user` 声明；`vfs_read` / `vfs_write` 参数名改为 `ubuf`。
2. `kernel/fs/vfs.c`：主线新增的 `vfs_sync()` 与分支的内核/用户双通道
   并存；`vfs_sync()` 保留在 `vfs_write()` 之后，双通道函数紧随其后。
3. `kernel/fs/ext2.c`：`ext2_file_ops` 采用分支的 `const` 表，但去掉
   `static`，因为主线新增的 `vfs_lazy_lookup()` 仍要把它挂到懒加载节点；
   `vfs.c` 的两处 `extern` 同步改为 `extern const vfs_file_ops_t`。

## 顺带修复的两个真实问题

### 1. 32 位角色不跟随用户切换

`auth64_current_role()` 原来无条件返回 `account.conf` 里的全局 `role`；
`mu_user_switch(1)` 切到普通用户后仍返回 developer(2)，导致
`p3-security/s3_normal_user_denied` 的 `normal role` 断言失败。
现改为：非 `MU_USER_OWNER` 一律返回 `ROLE_NORMAL`；机主才使用持久化
`role`，未配置时回落 `ROLE_DEVELOPER`。

### 2. 带盘冒烟测试盘没有 `/account.conf`

`tools/regress/make_smoke32_disk.sh` 从干净 `mke2fs` 盘开始，从未写入
账户夹具，而 p3 用例第一条断言要求 `auth64_is_configured()==1`。现注入
`user=dev / role=2 / hash=sha256(hepu123)`（口令仅回归夹具，不是发行版
默认口令），并在注入后把分区重新写回整盘。基线 `main` 同样复现该失败，
证明不是 VFS 契约合并引入。

## 边界

- 本次验证为 **QEMU 32 位**；64 位构建通过，但 VFS 契约仍只覆盖 32 位
  `kernel/fs`，64 位侧是独立 `vfs64` 子系统。
- `VFS_CONTRACT_LANDING.md` §9.2 的 v2 ABI（`*done` 出参、`long` 返回值）
  未迁移；`static const` ops 表进入 `.rodata` 的链接层优化未做。
- `VFS_CONTRACT_LANDING.md` §9.1 记录的两项 `heap_total == 0` KUNIT 失败
  是分支基线布局下的历史现象；在本次合并后的 main 布局下连续 3 次
  均 ALL PASS，未复现。保留原文作为历史记录。
