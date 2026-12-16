# P3-1 / Gate G5：系统内 TCC 自举（stage2）与编译运行 hello（已通过）

> 日期：2026-12-17　｜　结论：P3-1 完成，Gate G5 通过。
> 真实 QEMU 串口证据：`serial_g5_tcc_stage2_x264.txt`。

## 目标

在 HepuOS 系统内用 **bootstrap `hepu-cc`** 编译 TinyCC 0.9.28rc 源码，得到 `tcc.stage2`；再用 `tcc.stage2` 独立编译 hello 程序并运行，证明系统内编译器可以自举，而非只能用预置版本。

## 测试夹具

- 将 TinyCC 0.9.28rc 源码树（含单源编译需要的 `tcc.c`、`tcc.h`、`config.h`、`libtcc.c`、`tccpp.c`、`tccgen.c`、`tccelf.c`、`tccasm.c`、`tccdbg.c`、`tccrun.c`、`x86_64-*.c`、`i386-asm.c`、`stab.h`/`stab.def`、`tccdefs_.h` 等）放入测试 rootfs 的 `/usr/src/tcc/`。
- hello 源文件：`/usr/src/tcc/stage2_hello.c`（仓库对应 `tools/probes/p31_stage2_hello.c`）。
- 测试前需移除 `.git`、`*.o`、`*.a`、`*.exe`，避免打包宿主编译产物；本测试仅使用系统内源码与系统内编译器。

## 系统内步骤与结果（x264）

```text
P31-G5-START
cd /usr/src/tcc
/usr/bin/hepu-cc -I/usr/src/tcc -o /tmp/tcc.stage2 tcc.c
P31_BUILD_RC=0
/tmp/tcc.stage2 -v
tcc version 0.9.28rc (x86_64 Linux)
P31_VERSION_RC=0
/tmp/tcc.stage2 /usr/src/tcc/stage2_hello.c -o /tmp/stage2_hello
P31_HELLO_BUILD_RC=0
/tmp/stage2_hello
STAGE2-HELLO-OK
P31_HELLO_RUN_RC=0
P31-G5-DONE
```

关键事实：

- 系统内 `hepu-cc`（bootstrap TCC + 静态 musl sysroot）成功编译 TCC 单源树 `tcc.c`，产出 510739 字节的可执行 ELF64 `/tmp/tcc.stage2`（由日志 `exec: read 510739 bytes` 可核对）。
- `tcc.stage2 -v` 输出 `tcc version 0.9.28rc (x86_64 Linux)`，退出码 0。
- `tcc.stage2` 独立把 `stage2_hello.c` 编译并链接为 `/tmp/stage2_hello`，退出码 0；运行输出 `STAGE2-HELLO-OK`，退出码 0。
- 串口无 `PANIC`、`ENOSYS`、`UNMAPPED` 记录。
- 脚本：`tools/probes/p31_gate.sh`；日志：`docs/status/evidence-native-toolchain/serial_g5_tcc_stage2_x264.txt`。

## 失败与修复记录

- x262：只复制了 `*.c/*.h`，缺少 `stab.def`，bootstrap 编译报 `stab.h:11: error: include file 'stab.def' not found`；补齐完整源码树后通过。
- x263：Gate 脚本尝试在 rootfs 用 `cat > hello.c`，但测试 rootfs 没有 `/bin/cat`（`cat: not found`），导致 hello 源文件为空、stage2 报 `unresolved reference to 'main'`；改为预置源文件 `/usr/src/tcc/stage2_hello.c` 后通过。

## 已知边界

- 本次验证 stage2 编译并运行 hello；尚未替换 rootfs 常驻 `/usr/bin/tcc` 或验证 stage2 重新编译整个 TCC 二次自举（P3-2 再覆盖 `hbuild`/`hug` 自编译）。
