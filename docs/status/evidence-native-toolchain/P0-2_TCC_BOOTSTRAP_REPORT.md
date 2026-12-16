# P0-2：TCC bootstrap 启动摸底报告（2026-12-16）

结论：**通过，且超出最低验收**。宿主静态构建的 TinyCC 0.9.28rc 已能在 HepuOS 内以
Linux ABI 运行：`tcc -v` 正常输出版本；对 `hello.c` 能完成预处理/链接并写出输出
文件；`tcc -run hello.c` 直接在系统内编译执行并打印 `HELLO-NATIVE-OK`。

## 1. Bootstrap 口径（宿主仅生成工具）

- 宿主：Ubuntu 22.04 x86_64，gcc 11.4.0。
- musl：`ifduyue/musl` tag `v1.2.5`，commit `0784374`；静态安装到
  `/home/user/hepu-cache/musl64`（`--disable-shared`），生成 `musl-gcc`。
- TinyCC：`TinyCC/tinycc` commit `6b8bc7f`（`0.9.28rc 2026-12-15 mob@6b8bc7f`）。
  - 构建配置：`--prefix=/usr`、`musl-gcc` 包装器加 `-static`、`libtcc.a` 静态链接；
  - 额外链接对象 `gnu_abi_note.o`（`.note.ABI-tag`，`PT_NOTE/NT_GNU_ABI_TAG`）；
  - 链接参数 `-no-pie -Wl,-Ttext-segment=0x40000000`。
- 产物：`/usr/bin/tcc`（423 KB，ELF64 static，SHA256
  `789e4c0ce1d1f112312d0a7c8be22c301a91137b31c59638c3cd62195b1184f0`）。

### 关键 ABI 判定细节

HepuOS 的 `compat_gate_detect_elf()` 对无 PT_INTERP、无 GNU ABI note、且链接在
`[0x40000000,0x50000000)` 的静态 ELF 判为**原生** ABI。若 TCC 被这样判定，musl
启动调用 Linux `arch_prctl(158)` 会落到原生号表并返回 `ENOSYS`，随后 #GP（x231）。

解决方式不是改内核判定，而是给 bootstrap 产物加上静态 glibc 同样具备的
`.note.ABI-tag`（`PT_NOTE`），同时仍链接到 `0x40000000`。加载器因此判定
`ENV_LINUX_COMPAT`，Linux 号翻译启用，且原位映射无需 PIE 偏置。

## 2. Rootfs 放入内容（仅 P0-2 摸底所需）

- `/usr/bin/tcc`：宿主构建的 TCC；
- `/usr/lib/tcc/`：TCC 私有 `include/`、`libtcc1.a`、`bcheck.o` 等；
- `/usr/include/`：musl 1.2.5 头文件；
- `/usr/lib/x86_64-linux-gnu/`：musl 静态 `libc.a`、`libm.a`、`libpthread.a`、
  `libdl.a`、`libcrypt.a`、`crt1.o`、`crti.o`、`crtn.o`；
- `/bin/hello_tcc.c`：
  ```c
  #include <stdio.h>
  int main(void) { puts("HELLO-NATIVE-OK"); return 0; }
  ```

内核使用 `HEPU_TRACE_LINUX_SYSCALL=1` 构建（仅取证用）。

## 3. 实跑结果

| 运行 | `/sdlinput_cmd` | 结果 |
|---|---|---|
| x232 | `/bin/tcc -v` | 输出 `tcc version 0.9.28rc 2026-12-15 mob@6b8bc7f (x86_64 Linux)`，进程正常退出，`cmd returned 100`，无 panic |
| x235 | `/usr/bin/tcc -vv -static -Wl,-Ttext=0x40000000 -o /bin/hello_tcc /bin/hello_tcc.c` | 依次打开 `crt1.o`、`crti.o`、`hello_tcc.c`、`stdio.h`、`features.h`、`bits/alltypes.h`、`libc.a`、`libtcc1.a`、`crtn.o`，写出 `<- /bin/hello_tcc`，退出码 0；无 `ENOSYS`/`UNMAPPED-LNX`/异常 |
| x236 | `/usr/bin/tcc -run /bin/hello_tcc.c` | 系统内编译并执行成功，串口输出 **`HELLO-NATIVE-OK`**，退出码 0；无 panic |

原始日志：
- `serial_tcc_v_x232.txt`
- `serial_tcc_compile_x235.txt`
- `serial_tcc_run_x236.txt`

> 说明：当前 `runx.sh` 的 QEMU 命令带 `snapshot=on`，x235 写出的
> `/bin/hello_tcc` 不会回写磁盘，因此本阶段未做“另起一次启动直接执行输出 ELF”
> 的独立验证；这项归入 P1-1 Gate G1 的持久化/闭环验收，不能算已完成的 G1。

## 4. Syscall 清单（从 x235/x236 trace 统计）

### 已可用（本轮 TCC 路径实际命中，均返回成功或无异常）

| Hepu 号 | 名称 | x235 次数 | x236 次数 |
|---|---|---:|---:|
| 8 | `SYS_OPEN` | 17 | 17 |
| 9 | `SYS_READ` | 674 | 466 |
| 11 | `SYS_CLOSE` | 10 | 7 |
| 14 | `SYS_LSEEK` | 326 | 222 |
| 27 | `SYS_UNLINK` | 1 | 0 |
| 36 | `SYS_IOCTL` | 2 | 1 |
| 37 | `SYS_MMAP` | 49 | 47 |
| 38 | `SYS_MUNMAP` | 48 | 46 |
| 39 | `SYS_MPROTECT` | 0 | 2 |
| 64 | `SYS_BRK` | 2 | 2 |
| 106 | `SYS_LNX64_ARCH_PRCTL` | 1 | 1 |
| 108 | `SYS_LNX64_SET_TID` | 1 | 1 |
| 112 | `SYS_LNX64_WRITEV` | 52 | 1 |
| 228 | `SYS_EXIT_GROUP` | 1 | 1 |

对应的 Linux 号翻译来自 `compat_gate.c` 的 `linux_map`；`tcc -run` 额外验证了
`mprotect(10)` → `SYS_MPROTECT(39)` 路径。

### 缺失 / 语义不符（本轮路径）

- **未观察到** `[SYSCALL64] ENOSYS`、`[UNMAPPED-LNX]` 或用户态异常。
- 但仍有未覆盖风险：输出 ELF 的独立启动、系统内二次编译、`fork/exec/wait` 组合
  （`hepu-cc` 包装器/`&&` 串行执行）尚未验证，不能据此声称全量 Linux ABI 完备。
- `sys_execve` 目前是 HepuOS 的 spawn/同步模型，不等同 POSIX 原地 exec；
  这对后续 `hepu-cc`/`hbuild` 的进程模型有直接影响，P1-1 需要按实测处理。

### 阻塞/非阻塞差异

- 本轮 `tcc -v` / 编译 / `tcc -run` 未触发空管道读等阻塞路径；
- 既有 A3 结论仍有效：HepuOS 对空管道 `read()` 当前非阻塞（返回 -1），
  `forkexecprobe.c` 只能先 `waitpid` 再读管道缓冲。该项仍是 **P0-4** 待办。
- TCC 自身当前的 `open/read/lseek/close` 重路径均正常，没有出现需要等待才能继续的
  卡死；`tcc -run` 能一路跑到 `HELLO-NATIVE-OK` 并干净退出。

## 5. 复现（本地缓存路径）

```sh
# 已有产物：/home/user/hepu-cache/musl64, tcc-stage, rootsrc/usr/bin/tcc
cd /home/user/hepu-cache
./mkimg.sh "/usr/bin/tcc -run /bin/hello_tcc.c"
rm -f /tmp/hepu64-*.sock
./runx.sh /home/user/hepu-cache/logs/xNNN.log 30 55
# 串口应出现 HELLO-NATIVE-OK + [SELFTEST] cmd returned 100
```

内核 trace 版本构建：

```sh
cd /home/user/Doubao/chats/38452875115179010/hepu-os
rm -f build_x86_64/{lib64,syscall64_full,user_process,user_stack64}.o
make -C kernel/arch/x86_64 -j4 HEPU_TRACE_LINUX_SYSCALL=1
cd /home/user/hepu-cache && ./ink.sh
```

## 6. P0-2 判定

- [x] `tcc -v` 在 HepuOS 内运行成功
- [x] `hello.c` 预处理/编译/静态链接走到写出产物（`<- /bin/hello_tcc`）
- [x] `tcc -run hello.c` 输出 `HELLO-NATIVE-OK`
- [x] 已归档 trace 日志与 syscall 清单
- [ ] 输出 ELF 持久化并在新启动中执行 → 交 P1-1 Gate G1
