# 高基址 ET_DYN 的 AT_PHDR 探针证据（2026-12-11）

状态：已实测；本轮只回答“假设是否成立”，没有改内核 AT_PHDR 公式。

## 结论

`user_process.c` 现在算的是：

```c
phdr_va = code_vaddr + e_phoff;
```

这个**算术**与内核日志一致（`code_vaddr` 就是 `map_at`），但它默认了一个前提：
**程序头表所在的 PT_LOAD 会被加载，并且就在 `map_at + e_phoff`。**

- 普通 PIE：头段在 vaddr 0、代码段在 0x1000，间隔 0x1000 ≤ 0x10000，
  `elf64_scan_segments()` 会把 `code_start` 下移到 0，头段被加载，前提成立。
- 非零链接基址 ET_DYN（`-Wl,-Ttext=0x10000000`）：头段仍在 vaddr 0，代码段在
  0x10000000，间隔 0x10000000 > 0x10000，`code_start` 保持 0x10000000，
  `elf64_load_biased()` 按 `p_vaddr < code_start` 跳过整个头段，前提不成立。

结果不是“公式算错”，而是 **AT_PHDR 指向了代码段里的字节**：
`0x50000040` 处第一个程序头的 `p_type` 读成 `0xe045c6d8`，不是 `PT_LOAD(1)`。

## 实测矩阵

| 程序 | 链接方式 | `code_start` | `AT_PHDR` | `AT_PHDR` 处 `p_type` | 结论 |
|---|---|---:|---:|---:|---|
| `at_phdr_normal.elf` | 普通 `-static-pie` | `0x0` | `0x50000040` | `0x1` (`PT_LOAD`) | `PROBE RESULT=OK` |
| `at_phdr_highbase.elf` | `-static-pie -Wl,-Ttext=0x10000000` | `0x10000000` | `0x50000040` | `0xe045c6d8` | `PROBE RESULT=BAD` |

高基址 ELF 的程序头布局（`readelf -l`）：

```text
LOAD  0x000000 0x0000000000000000  ...  <- ELF 头 + 程序头表
LOAD  0x001000 0x0000000010000000  ...  <- 代码
LOAD  0x002000 0x0000000010001000  ...
LOAD  0x002f20 0x0000000010002f20  ...
```

内核日志（高基址）：

```text
[ELF64] Total memory needed: 0x3000 bytes
        (code_start=0x10000000, map_at=0x50000000)
[ELF64] Segment 0x1: vaddr=0x10000000, filesz=0x2E1, memsz=0x2E1
[ELF64] Segment 0x2: vaddr=0x10001000, ...
[ELF64] Segment 0x3: vaddr=0x10002F20, ...
[USER64] Mapped code: 3 pages @ 0x0000000050000000
PROBE AT_PHDR=0x0000000050000040
PROBE PTYPE=0x00000000e045c6d8
PROBE RESULT=BAD
```

普通 PIE 对照：

```text
[ELF64] Total memory needed: 0x4000 bytes
        (code_start=0x0, map_at=0x50000000)
[ELF64] Segment 0x0: vaddr=0x0, filesz=0x329, memsz=0x329
...
PROBE AT_PHDR=0x0000000050000040
PROBE PTYPE=0x0000000000000001
PROBE RESULT=OK
```

## 影响与边界

- 当前默认镜像里没有非零链接基址的 ET_DYN，所以 `v0.69.1` 不受影响。
- 若以后用高基址 ET_DYN 做兼容性测试，glibc static-PIE / `ld.so` 可能在
  `main` 之前就因为 AT_PHDR 无效而失败；本次探针本身不依赖 glibc，所以能
  跑到打印结论。
- **不能只改 `phdr_va` 公式。** 头段没有被映射，换任何算术都指不到有效程序头。
  要支持这种布局，需要改 loader 的镜像模型（保留并映射低地址头段、用统一的
  `load_bias = map_at - min_vaddr`），或者明确拒绝 `min_vaddr` 与 `code_start`
  相差超过 64KB 的 ET_DYN；这是下一项独立改动，不在本轮范围。

## 复现

```bash
QEMU64=/path/to/qemu-system-x86_64 \
python3 tools/probe_at_phdr_highbase.py \
  --out-dir /tmp/atphdr-evidence
```

脚本会编译两个探针、注入镜像副本、启动 QEMU，并从 pre-desktop 串口 shell
执行；默认断言 `highbase=BAD, normal=OK`。等 loader 修好后，把
`--expect-high ok` 打开即可当回归门禁。

原始输出：

- `raw/serial_highbase.txt`
- `raw/serial_normal.txt`
- `raw/readelf_highbase.txt`
- `raw/readelf_normal.txt`
- `raw/qemu.txt`
