# VFS ops 契约落地记录（UNIX_LESSONS.md 第一节）

- 分支：`fix/vfs-contract`，基线 commit `391e1db`
- **2026-11-30 状态：已合并到 `main`（合并提交 `9ce1d6b`，后续 `28c4f09` / `8eeeccb`）。`tools/gate.sh` → `GATE: PASS`：32/64 构建 0 error、VFS 写读 PASS、带盘 p3-security 2/2/0、KUNIT 连续 3 次 ALL PASS。合并记录与证据见 `docs/status/vfs-contract-2026-11-30/`。§9.1 的 `heap_total == 0` 两项失败是分支基线布局下的历史现象，在 main 布局下未复现。**
- 范围：32 位（i386）VFS ops 契约落地；64 位侧独立子系统，结论见第 8 节
- 契约语义以 `docs/design/UNIX_LESSONS.md` 第一节为准，本文不改契约语义

## 1. 契约落地总览

四条铁律在本分支的对应实现：

| 铁律 | 落地方式 |
|---|---|
| 1. ubuf 永远是用户指针，内核负责校验与拷贝 | 每个设备/文件系统把原 ops 函数体拆成 `*_core`（kbuf 为内核缓冲）与用户通道包装；包装经 VFS 共用辅助 `vfs_op_read_user` / `vfs_op_write_user` 在内核暂存缓冲与 ubuf 之间走 `copy_to_user` / `copy_from_user`。ops 表上注册的 read/write 只服务用户指针。 |
| 2. 短读写回报字节数，返回值只表成功/失败 | v1 沿用现有 int 字节数 ABI（≥0 为字节数，<0 为错误码）；`*done` 出参迁移留待 v2。返回值语义逐处盘点见第 5 节。 |
| 3. 字段只增不改 | ops 结构体在尾部追加 `read_core` / `write_core` 两个函数指针，未改动既有 open/close/read/write/ioctl 字段顺序与签名。 |
| 4. ops 表编译期常量 | 所有注册点改为 `static const vfs_file_ops_t`；vnode 持有 `const vfs_file_ops_t *`；头文件注释写死“字段只增不改、不得运行时替换函数指针”。 |

### 双通道划分（解决“内核内部调用方把内核缓冲当 ubuf”）

- 用户通道：`vfs_read` / `vfs_write`（`kernel/fs/vfs.c:233` / `:247`），仅由 syscall 入口调用，ubuf 为用户指针。
- 内核内部通道：`vfs_read_kernel` / `vfs_write_kernel`（`vfs.c:267` / `:281`），kbuf 为内核缓冲，直调 `read_core` / `write_core`，不做用户指针校验；core 为 NULL 返回 -1。
- 共用用户包装：`vfs_op_read_user`（`vfs.c:300`）、`vfs_op_write_user`（`vfs.c:322`）：kmalloc 暂存缓冲 → core 读写 → `copy_to_user` / `copy_from_user`；失败路径 kfree。

## 2. 现状盘点与逐处改造清单

全仓 grep 确认 `vfs_file_ops_t` 出现于 32 位侧：`kernel/include/vfs.h`、`kernel/fs/devfs.c`、`kernel/fs/initrd_vfs.c`、`kernel/fs/ext2.c`、`kernel/fs/ext2_dir.c`、`services/compat/binfmt_elf.c`（仅 extern）。64 位侧为独立 `devfs_ops_t`，见第 8 节。

改造前：ops 的 read/write 直接把 `buf` 交给 `memcpy` / `ext2_read_data` / `ext2_write_data`，未区分用户/内核来源；内核内部调用方（ELF/initrd 加载、shell 写文件、MAC 规则写、字体加载、安装器）把内核缓冲当 buf 传进同一 read/write。

### 2.1 ops 实现拆分（core + 用户包装）

| 文件:函数:行 | 改前做法 | 改后做法 | 直接解引用 ubuf 违规数 |
|---|---|---|---|
| `kernel/fs/devfs.c:33` `dev_null_write_core` | null 写原函数体 | 内核缓冲 core；null 丢弃写入 | 0 |
| `kernel/fs/devfs.c:44` `dev_null_write` | 直调原实现 | 用户包装 → `vfs_op_write_user` | 0 |
| `kernel/fs/devfs.c:47` `null_ops` | 非 const 表 | `static const`，挂 `write_core` | — |
| `kernel/fs/devfs.c:56` `dev_zero_read_core` | zero 读原函数体（填 buf 零） | 内核缓冲 core，填 kbuf | 0 |
| `kernel/fs/devfs.c:65` `dev_zero_read` | 直调原实现 | 用户包装 → `vfs_op_read_user` | 0 |
| `kernel/fs/devfs.c:68` `zero_ops` | 非 const 表 | `static const`，挂 `read_core`/`write_core` | — |
| `kernel/fs/devfs.c:78` `dev_fb0_read_core` | fb0 读原函数体 | 内核缓冲 core | 0 |
| `kernel/fs/devfs.c:93` `dev_fb0_read` | 直调原实现 | 用户包装 → `vfs_op_read_user` | 0 |
| `kernel/fs/devfs.c:96` `dev_fb0_write_core` | fb0 写原函数体 | 内核缓冲 core | 0 |
| `kernel/fs/devfs.c:111` `dev_fb0_write` | 直调原实现 | 用户包装 → `vfs_op_write_user` | 0 |
| `kernel/fs/devfs.c:114` `fb0_ops` | 非 const 表 | `static const`，挂两个 core | — |
| `kernel/fs/devfs.c:124` `dev_mem_read_core` | mem 读原函数体 | 内核缓冲 core | 0 |
| `kernel/fs/devfs.c:133` `dev_mem_read` | 直调原实现 | 用户包装 → `vfs_op_read_user` | 0 |
| `kernel/fs/devfs.c:136` `dev_mem_write_core` | mem 写原函数体 | 内核缓冲 core | 0 |
| `kernel/fs/devfs.c:145` `dev_mem_write` | 直调原实现 | 用户包装 → `vfs_op_write_user` | 0 |
| `kernel/fs/devfs.c:148` `mem_ops` | 非 const 表 | `static const`，挂两个 core | — |
| `kernel/fs/devfs.c:159` `dev_console_read_core` | console 读原函数体 | 内核缓冲 core | 0 |
| `kernel/fs/devfs.c:177` `dev_console_read` | 直调原实现 | 用户包装 → `vfs_op_read_user` | 0 |
| `kernel/fs/devfs.c:180` `dev_console_write_core` | console 写原函数体 | 内核缓冲 core | 0 |
| `kernel/fs/devfs.c:194` `dev_console_write` | 直调原实现 | 用户包装 → `vfs_op_write_user` | 0 |
| `kernel/fs/devfs.c:198` `console_ops` | 非 const 导出表 | `const vfs_file_ops_t`，挂两个 core | — |
| `kernel/fs/ext2.c:241` `ext2_vfs_read_core` | `ext2_vfs_read` 直接 `ext2_read_data(...,buf,...)` | 内核缓冲 core，交 `ext2_read_data(...,kbuf,...)` | 0 |
| `kernel/fs/ext2.c:260` `ext2_vfs_read` | 直调 core 同名 | 用户包装 → `vfs_op_read_user` | 0 |
| `kernel/fs/ext2.c:267` `ext2_file_ops` | 非 const 表 | `static const`，挂 `read_core`/`write_core` | — |
| `kernel/fs/ext2_dir.c:115` `ext2_vfs_write_core` | `ext2_vfs_write` 直接 `ext2_write_data(...,buf,...)` | 内核缓冲 core，交 `ext2_write_data(...,kbuf,...)` | 0 |
| `kernel/fs/ext2_dir.c:136` `ext2_vfs_write` | 直调 core 同名 | 用户包装 → `vfs_op_write_user` | 0 |
| `kernel/fs/initrd_vfs.c:19` `initrd_vfs_read_core` | `memcpy(buf, data+offset, size)` | `memcpy(kbuf, data+offset, size)` | 0 |
| `kernel/fs/initrd_vfs.c:33` `initrd_vfs_read` | 直调原实现 | 用户包装 → `vfs_op_read_user` | 0 |
| `kernel/fs/initrd_vfs.c:37` `initrd_file_ops` | 非 const 表 | `static const`，挂 `read_core` | — |

> 说明：`kernel/sched/mobile_sms.c:685` 出现的 `char ubuf[8]` 是函数内**局部栈缓冲**（拼 SMS 文本），不是 ops 用户指针，不属于违规，未改动。

### 2.2 内核内部调用方切到内核通道

| 文件:行 | 改前 | 改后 |
|---|---|---|
| `kernel/arch/x86/hpkg_install.c:140` | `vfs_write(fd, tar_data+pos, file_size)` | `vfs_write_kernel(fd, tar_data+pos, file_size)` |
| `kernel/arch/x86/hpkg_install.c:247` | `vfs_read(fd, pkg_data, pkg_size)` | `vfs_read_kernel(fd, pkg_data, pkg_size)` |
| `kernel/sched/sched.c:509` | `vfs_read(fd, header, 64)` | `vfs_read_kernel(fd, header, 64)` |
| `kernel/sched/shell.c:99` | `ext2_vfs_write(&tmp_node, 0, text, …)` | `ext2_vfs_write_core(&tmp_node, 0, text, …)` |
| `kernel/sched/shell_cmd_ui.c:901` | `vfs_read(fd, font_data, file_size)` | `vfs_read_kernel(fd, font_data, file_size)` |
| `kernel/security/mac.c:252` | `ext2_vfs_write(&tmp_node, 0, buf, len)` | `ext2_vfs_write_core(&tmp_node, 0, buf, len)` |
| `services/compat/binfmt_elf_dynamic.c:302` | `vfs_read(fd, lib_data, fsize)` | `vfs_read_kernel(fd, lib_data, fsize)` |
| `services/compat/binfmt_elf_dynamic.c:414` | `vfs_read(interp_fd, interp_data, …)` | `vfs_read_kernel(interp_fd, interp_data, …)` |
| `services/compat/binfmt_elf.c:286` | `extern vfs_file_ops_t console_ops` | `extern const vfs_file_ops_t console_ops` |

用户通道（`vfs_read` / `vfs_write`）现存调用方仅剩 syscall 入口 `kernel/arch/x86/sys_fs.c:120`（sys_read）与 `:133`（sys_write）。

## 3. 契约固化（铁律 3 / 4）

- `kernel/include/vfs.h:55-65`：ops 结构体尾部追加 `read_core` / `write_core`；既有字段顺序与签名不变。
- `kernel/include/vfs.h:84`：vnode 的 `ops` 由 `vfs_file_ops_t *` 改为 `const vfs_file_ops_t *`。
- 所有注册点（见 2.1 表）改为 `static const vfs_file_ops_t`；`console_ops` 导出为 `const`。
- 头文件 `vfs.h:39-54` 注释写死四条铁律与双通道划分；结构体字段只增不改。

> 工具链备注：本版链接脚本/编译参数未把这些 `static const` 结构体拆进 `.rodata`，`nm` 下仍落在 `.data`（`d`/`D`）段；源码层 `const` 限定已就位，编译期不允许修改、不允许运行时替换函数指针。段归属优化留待后续链接层调整。

## 4. CI 静态门禁

新增 `tools/check_vfs_ops.sh`（可执行）：

- 扫描 `kernel/`、`services/` 下含 `vfs_file_ops_t` 的 `.c`。
- 规则 1：ops 表定义必须带 `const`。
- 规则 2：收集表中 `.read/.write/.open/.close/.ioctl` 注册函数名，优先在注册点所在文件内解析定义（避免与 64 位 `devfs64.c` 同名函数串台），大括号配平提取函数体，匹配违规形态：`ubuf[`、`ubuf->`、`*(cast*)ubuf`、`(cast*)ubuf` 取别名、`memcpy/memmove/memset` 行内含 ubuf、`ubuf +` 算术。`*_core`（kbuf 内核通道）不在扫描范围。
- 接入点：
  - root `Makefile:593` 目标 `check-vfs`；`Makefile:597` `check: check-vfs`。
  - `tools/regress/run_tests.sh:29-33` B2 段调用，日志 `$T/vfs_ops.log`。

### 门禁自测证据

正式扫描（仓库当前状态）：

```
$ bash tools/check_vfs_ops.sh
[VFS-OPS] OK: 0 处违规, ops 表均为编译期 const
gate_exit=0
```

显式反例（临时在 `services/compat/_vfs_gate_tmp_bad.c` 放一个非 const 表 + 两类违规，跑完删除）：

```
===== RUN A: 含反例文件 =====
[VFS-OPS] FAIL: services/compat/_vfs_gate_tmp_bad.c:11: ops 表未声明为 const: static vfs_file_ops_t bad_tmp_ops = {
[VFS-OPS] FAIL: services/compat/_vfs_gate_tmp_bad.c:6: 注册函数 bad_tmp_read 直接解引用 ubuf: uint32_t x = *(uint32_t *)ubuf;
[VFS-OPS] FAIL: services/compat/_vfs_gate_tmp_bad.c:7: 注册函数 bad_tmp_read 直接解引用 ubuf: memcpy(ubuf, ubuf + offset, size);
[VFS-OPS] 违规 3 处, 门禁失败
gate_exit=1

===== RUN B: 删除反例文件后复扫 =====
[VFS-OPS] OK: 0 处违规, ops 表均为编译期 const
gate_exit=0
```

`tools/check_vfs_ops.sh --selftest` 另在 `mktemp -d` 内构造同类反例，`trap` 退出时清理；实测捕获 2 处解引用违规，selftest 退出码 0。

## 5. 铁律 2 返回值语义盘点

- 现有 ABI：read/write 返回 int；≥0 为已搬运字节数，<0 为错误码。v1 未迁移到契约文档示例的 `*done` 出参（留 v2 结构化）。
- 逐处确认：`vfs.c:243`、`:257`、`:277`、`:291` 等所有 position 推进均有 `ret > 0` 守卫；负返回不会被当作字节数累加 position。
- 用户包装 `vfs_op_read_user` 返回 core 读到的 `n`；`vfs_op_write_user` 返回 core 写入字节数；`copy_to_user` / `copy_from_user` 失败路径 kfree 并返回 -1。
- 未发现把负返回值当字节数使用的调用点。

## 6. 新增只读设备 `/dev/rocfg`

`kernel/fs/devfs.c`：

- `:210` `rocfg_blob`：只读样例内容。
- `:212` `dev_rocfg_open`、`:218` `dev_rocfg_read_core`、`:233` `dev_rocfg_close`：仅实现 open/read/close。
- `:228` `dev_rocfg_read`：用户通道包装 → `vfs_op_read_user`。
- `:239` `rocfg_ops`：`static const` 表，只挂 open/close/read/read_core，**未挂 write / write_core / ioctl**。
- `:305-308` `devfs_init` 创建节点并绑定 `&rocfg_ops`；`:247` `dev_rocfg_selftest()` 在 devfs_init 末尾经内核内部通道读一次并打串口。

新增设备未改任何调用方代码：sys_read/sys_write 经 `vfs_read`/`vfs_write` 通用分发，新设备自动接入。

串口证据（32 位 QEMU，`.qemu-logs/clean.log`）：

```
[DEVFS] rocfg selftest: HEPU VFS CONTRACT v1: /dev/rocfg read-only device
```

## 7. 构建与运行证据

### 7.1 32 位根构建

- 命令：`make -j2`（`flock /tmp/hepu-build.lock` 串行化）
- 结果：退出码 0；产物 `build_v250/hepu-kernel.bin`（3,765,893 字节）、`build_v250/kernel.elf`。

### 7.2 64 位构建

- 命令：`make -C kernel/arch/x86_64 clean && make -C kernel/arch/x86_64 -j2`
- 结果：退出码 0；`build_x86_64/hepu-kernel64.bin` = 969,072 字节，硬上限 1,048,576 字节，**未超限**。

### 7.3 KUNIT 对照（同环境、同 QEMU 参数）

干净基线（detached `391e1db`，独立临时克隆重建重跑）：6 个既有失败。
本分支纯净契约构建：8 个失败 = 基线 6 个 + 新增 2 个。

| 用例 | 基线 | 本分支 |
|---|---|---|
| syscall deep / syscall table complete | FAIL | FAIL（既有） |
| user scenario / boot complete | FAIL | FAIL（既有） |
| user scenario / interrupts active | FAIL | FAIL（既有） |
| user scenario / datetime | FAIL | FAIL（既有） |
| integration / flow syscall seq | FAIL | FAIL（既有） |
| security E2E / boundary max size | FAIL | FAIL（既有） |
| integration / subsystem memory | PASS | **FAIL（新增）** |
| performance / perf memory usage | PASS | **FAIL（新增）** |

filesystem E2E 套件 13 例（`0xD`）在本分支构建中无 FAIL 行；fs / fs deep 套件通过。

## 8. 64 位侧结论

- `kernel/arch/x86_64/` 不 include `vfs.h`，不使用 `vfs_file_ops_t`；其设备表是独立的 `devfs_ops_t`（`kernel/arch/x86_64/devfs64.c`，按值传参，当前为无调用方死代码）。
- 64 位文件读写路径 `kernel/arch/x86_64/fs_rw_sys.c` 早已采用 kbuf 暂存 + `copy_from_user` / `copy_to_user` 模式（`:59-73` write、`:97-111` read、`:131` 起），与本契约要求一致。
- 本分支未改动任何 `arch/x86_64` 源文件；64 位对象从当前树干净重建通过（见 7.2）。契约不影响 64 位侧。

## 9. 未完成 / 未定性项（如实记录）

### 9.1 新增 KUNIT 回归：`heap_total == 0`（未在本任务范围内安全修复）

- 现象：`integration/subsystem memory`、`performance/perf memory usage` 两项在本分支失败，断言均为 `kheap_stats(&used,&free,&total); KUNIT_ASSERT(total > 0)`；实测运行时 `heap_total == 0`。
- 对照：同一台机器、同一 QEMU 参数，干净基线 `391e1db` 重建重跑这两项通过；本分支纯净契约构建（无任何诊断探针）稳定复现。
- 已定位的窗口：临时串口探针（已从本分支 `git checkout --` 撤回，不在最终改动清单）显示 `kheap_init` 时 `heap_total=0x03000000` 正常；在 `pae_init()` 内部被清零。PAE 的 PD/PT 走 `kmalloc_aligned(4096, 4096)`：基线 3 个 4K 对齐分配全在主堆；本分支第 1–3 个在主堆，第 4 个回落 `kf_pool` 24MB bump 兜底池。主堆首链在此布局下无法再服务第 4 个连续 8200 字节块。
- 已排除：本分支未改 `kheap.c` / `kernel_init.c` / `kernel.c` / `init_sequence.c` 本体；两边 mem_kb、heap_size 一致；镜像内 `kheap_stats`、`heap_total` 各唯一符号；`heap_total` 唯一赋值点 `kernel/mm/kheap.c:207`（kheap_init 内），`kheap_init` 唯一调用点 `kernel/arch/x86/kernel_init.c:483`；无第二次 bss 清零；本分支未新增 bss 静态（`size` 对比 bss 与基线相同）。
- 尚未逐行定性：kf_pool 兜底池内页表结构写如何波及紧邻的 kheap 静态变量（`heap_total` 位于池起点之前 0x1C 字节，静态相邻）；主堆首链为何在本分支布局下提前无法服务 4K 对齐块。
- 倾向判断：这是既有 32 位 kheap 首链 + PAE 对齐分配 + kf_pool 兜底路径的脆弱性，被本分支镜像布局位移（text +1712B、data +96B，bss 块整体后移一页）触发；契约代码本身在 pae_init 时尚未被运行调用。盲修分配器/PAE 风险高，超出本次 VFS 契约任务范围，未在本分支改动。
- 建议后续：单独开 kheap/PAE 健壮性任务，核查主堆首链分裂/合并与 4K 对齐分配在兜底池中的对齐保证，并补充布局无关的堆完整性自检。

### 9.2 契约 ABI 未迁移

- 铁律 2 的 `*done` 出参、`long` 返回值未在 v1 落地；当前仍为 int 字节数 ABI。属契约文档中标注的 v2 事项。
- `static const` ops 表未进入 `.rodata`（见第 3 节备注），链接层优化留待后续。

### 9.3 收尾说明

- 临时对照克隆、早期诊断探针日志均不属于本分支改动；提交前已从本分支工作区撤回诊断文件。
- 本分支只提交 `fix/vfs-contract` 上的契约改动；未 push、未 merge 到 main、未改动主仓库 hepu-os。
