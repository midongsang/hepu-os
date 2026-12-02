# DOC-03：OVERVIEW 证据审计基线

本目录保存 `DOC-03` 使用的 64 位启动原始串口，避免证据只留在 `/tmp`。

## 文件

| 文件 | 来源 | 用途 |
|---|---|---|
| `overview64-serial.txt` | `/tmp/hepu64_gate_run/shell-up/serial-full.txt` 原样复制 | 64 位 UP shell 启动串口，930 行；用于 ext2/VFS/sec_test/CSPRNG/APIC/ACPI/VBE/PS2 等条目 |
| `selected-lines.txt` | 从上述串口按关键字抽取 | 快速核对 SMEP/SMAP、EXT2_64、S4、AHCI/AC97/RTL8139/e1000、PCI/APIC/ACPI |

## 关键断言

- `[EXT2_64] ext2 found on master drive`、`[EXT2_64] Verify read: HepuOS 64-bit ext2 write test OK!`
- `[S4] mkdir PASS`、`[S4] write-read PASS`、`[S4] getdents-nonroot PASS`、`[S4] fs selftest PASS`
- `SEC-OK valid user write`、`SEC-TEST DONE`
- `[CSPRNG] algo: ChaCha20`
- `[PCI64] enumerate count=5`、`[APIC64]`、`[ACPI]`
- `SMEP not supported by CPU (not enabled)`、`SMAP not supported by CPU (not enabled)`、`SMEP=off SMAP=off`
- `[AHCI64] No AHCI controller found`、`[AC97] No AC'97 audio device found`、`[RTL8139] Device not found`、`[E1000] Device not found`

## 边界

- 这是 QEMU TCG 的 64 位 UP 启动；SMEP/SMAP 未由 CPU 暴露，不能作为“已启用”的 64 位证据。
- `[E1000] Device not found` 来自无网卡门禁；e1000 的 64 位收发证据在 `docs/status/evidence-showcase-0.63.0/`，不以此串口否定。
- 本目录只用于 `DOC-03` 文档审计，不改变 `OPEN-04` 的安装/独立启动结论。
