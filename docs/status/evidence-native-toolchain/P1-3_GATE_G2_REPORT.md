# P1-3 / Gate G2：原生 `hbuild` 构建器（已通过）

> 日期：2026-12-16　｜　结论：P1-3 完成，Gate G2 通过。
> 源码：`tools/hbuild/hbuild.c`（单文件 C，静态 musl + TinyCC 目标）。

## 实现

- 命令：`hbuild init [name]`、`hbuild build`、`hbuild run [args...]`、`hbuild clean`、`hbuild --version`。
- `hepu.json` 字段：`name`、`version`、`type`（`executable` / `static_library`）、`sources`、`include_dirs`、`library_dirs`、`libraries`、`cflags`、`output`；内置最小 JSON 解析器，无需 Python/宿主工具。
- `build`：
  - 可执行工程：调用系统内 `/usr/bin/hepu-cc`，拼装 `cflags` / `-I` / `sources` / `-L` / `-l` / `-o`，生成静态 musl ELF64。
  - 静态库工程：逐源文件 `hepu-cc -c` 生成 `build/obj_N.o`，再用 `hepu-cc -ar rcs` 归档为 `.a`。
  - 每次构建输出大小与 FNV-1a 64 指纹，用于验证重复构建一致性。
- `run`：`fork + execve` 运行输出程序，`waitpid` 回传退出码。
- `init hello`：生成 `hello/hepu.json` 与 `hello/src/main.c`（输出 `HELLO-NATIVE-OK`），模板同步于 `hug-sdk/examples/hello-cli/`。
- `clean`：删除输出与对象文件并移除 `build/`。
- `pack` 暂返回提示码 2，按路线留待 P1-4 与 `hug` v2 一起接通。

## Gate G2 证据（x259）

在 HepuOS 内先用系统内 `hepu-cc` 编译 `hbuild.c` 自身，再执行 `hbuild init hello && cd hello && hbuild build && hbuild run`，随后 clean/build 共 3 次：

```text
P13-G2-START
P13_SELF_BUILD_RC=0
[hbuild] initialized hello
P13_INIT_RC=0
[hbuild] hello 0.1.0 (executable), 1 source(s)
[hbuild] cc -o build/hello (1 source(s))
[hbuild] built build/hello size=11080 fnv1a64=d1a4cfbb6d15febc
P13_BUILD1_RC=0
HELLO-NATIVE-OK
P13_RUN1_RC=0
[hbuild] clean build/
P13_CLEAN_RC=0
[hbuild] built build/hello size=11080 fnv1a64=d1a4cfbb6d15febc
P13_BUILD2_RC=0
[hbuild] built build/hello size=11080 fnv1a64=d1a4cfbb6d15febc
P13_BUILD3_RC=0
HELLO-NATIVE-OK
P13_RUN3_RC=0
P13-G2-DONE
```

验证点：

- 系统内 `hepu-cc` 成功编译 `hbuild` 自身（`P13_SELF_BUILD_RC=0`）。
- `hbuild init hello && cd hello && hbuild build && hbuild run` 成功，输出 `HELLO-NATIVE-OK` 且退出码 0。
- 3 次 clean 后重建产物大小与指纹完全一致：`size=11080 fnv1a64=d1a4cfbb6d15febc`。
- 无 `PANIC` / `ENOSYS` / `[UNMAPPED-LNX]`。
- 原始日志：`serial_g2_hbuild_x259.txt`；脚本：`tools/probes/p13_gate.sh`。

## 多文件与静态库补充验证（x258）

- 多文件工程（2 个 C 源 + 头文件目录）：编译成功，运行输出 `MULTI-OK 42`。
- 静态库工程：`hepu-cc -c` + `hepu-cc -ar rcs` 生成 `build/libadd.a`（1182 B）。
- 使用工程：通过 `include_dirs` / `library_dirs` / `libraries` 成功链接 `libadd.a`，运行输出 `USE-LIB-OK 42`。
- 原始日志：`serial_p13_multilib_x258.txt`；测试工程源文件在 `tools/hbuild/tests/`（测试时置于 rootfs `/usr/src/hbuild/test_*`），脚本 `tools/probes/p13_extra.sh`。

## 已知边界

- `hepu.json` 是受控子集，不支持嵌套对象/条件编译/外部包管理器。
- `clean` 按当前配置计算输出/对象路径删除，不递归清空未知文件。
- `pack` 属于 P1-4。
