# P1-4 / Gate G3：原生 `hug` v2、`hbuild pack` 与安装启动（已通过）

> 日期：2026-12-16　｜　结论：P1-4 完成，Gate G3 通过。
> 源码：`tools/hug/hug.c`（单文件 C，静态 musl + TinyCC 目标）。

## 实现

### `hug` v0.2 命令

- `hug pack <dir> <out.hug>`：写 HUG2 头部（64 B）、未压缩 UTF-8 manifest + CRC32、独立 ELF64 段、可选 resources（`flags2=0`，未压缩记录序列）；manifest 用 `resources` 数组显式列资源路径。
- `hug unpack <file.hug> <dir>`：还原 manifest.json、资源与 ELF（写入 entry 相对路径并 chmod 0755）；支持 HUG2、HUG1（zlib inflate 后解包 payload）与 HUG0。
- `hug info <file.hug>`：输出 manifest 字段、ELF `e_type`/`e_entry`/ABI 判定（`native` / `linux-compat`）、资源计数与签名状态；支持 HUG0/HUG1/HUG2。
- `hug verify <file.hug>`：HUG2 校验头部字段/对齐/越界、manifest CRC32、JSON 结构、ELF64 x86_64、资源记录安全路径与重复名；HUG1 用内置 RFC1951 inflate 校验 manifest/payload/zlib；HUG0 校验结构与 manifest；未签名报告 `unsigned`。
- `hug install <file.hug>`：仅接受 HUG2；安装到 `/data/apps/<app_id>/`，写 `manifest.json`、资源，按 manifest `entry` 写 ELF 并设 0755，可从 shell 直接执行。
- 内置自包含 inflate 实现（取自内核 png64 的 RFC1951 解码），无外部 zlib 依赖。

### `hbuild pack`

- `hbuild pack [output.hug]`：先构建工程，再生成 HUG2 manifest（`app_id=com.hepu.<name>`、`abi=hepu-elf64`、`entry=bin/<name>`、`version_code=1`、`min_os_version=0.69.1`），暂存 ELF 到 `.hbuild_pack/bin/<name>` 并调用系统内 `/usr/bin/hug pack`，默认输出 `build/<name>.hug`，完成后清理暂存目录。

## Gate G3 证据（x261）

系统内先用 `hepu-cc` 编译 `hug.c`（`/usr/bin/hug`）与 `hbuild.c`（`/usr/bin/hbuild`），随后：

```text
P14_HUG_BUILD_RC=0
P14_HBUILD_BUILD_RC=0
[hbuild] initialized hello
P14_INIT_RC=0
[hbuild] built build/hello size=11080 fnv1a64=d1a4cfbb6d15febc
P14_BUILD_RC=0
HUG2 PACK OK file=build/hello.hug total=11448 manifest=301 elf=11080 resources=0 count=0 crc32=e6058db3
[hbuild] packed build/hello.hug
P14_PACK_RC=0
HUG2 VERIFY OK (manifest_crc32=e6058db3, elf=11080, resources=0, signature=unsigned)
P14_VERIFY_RC=0
format: HUG2
app_id: com.hepu.hello
app_name: hello
version: 0.1.0
abi: hepu-elf64 (header abi_version=1)
entry: bin/hello
manifest: offset=64 size=301 crc32=e6058db3
elf: offset=368 size=11080 type=ET_EXEC entry=0x50002660 abi=linux-compat
resources: offset=0 stored=0 raw=0 flags2=0 count=0
signature: none (unsigned)
P14_INFO_RC=0
HUG2 INSTALL OK app_id=com.hepu.hello
P14_INSTALL_RC=0
HELLO-NATIVE-OK
P14_RUN_INSTALLED_RC=0
HUG2 UNPACK OK -> /tmp/hello_unpack (resources=0)
P14_UNPACK_RC=0
HELLO-NATIVE-OK
P14_RUN_UNPACKED_RC=0
```

验证点：

- 系统内 `hepu-cc` 编译 `hug` 与 `hbuild` 均成功。
- `hbuild pack` 生成 HUG2 `build/hello.hug`；`hug verify` 通过；`hug info` 输出 ELF 类型/入口/ABI。
- `hug install` 安装到 `/data/apps/com.hepu.hello/`，从 shell 直接执行 `/data/apps/com.hepu.hello/bin/hello` 输出 `HELLO-NATIVE-OK`，退出码 0。
- `hug unpack` 后运行解包出的 `bin/hello` 同样输出 `HELLO-NATIVE-OK`。
- 无 `PANIC` / `ENOSYS` / `[UNMAPPED-LNX]`。
- 原始日志：`serial_g3_hug_x261.txt`；脚本：`tools/probes/p14_gate.sh`。

## 旧 HUG0/HUG1 读取回归（同一 x261）

- HUG0（`legacy_hug0.hug`，`tools/mkhug.py` 生成）：`HUG0 VERIFY OK`、`hug info` 正常输出 manifest/code 信息（`P14_HUG0_VERIFY_RC=0`、`P14_HUG0_INFO_RC=0`）。
- HUG1（`legacy_hug1.hug`，`hug-sdk/tools/hugtool.py pack` 生成）：`HUG1 VERIFY OK`、`hug info` 正常、`hug unpack` 还原 `manifest.json` 与 `bin/hello.c`（`HUG1-MANIFEST-OK`、`HUG1-PAYLOAD-OK`）。

## HUG2 资源区验证（同一 x261）

- `hug pack /usr/share/hugtests/resapp /tmp/resdemo.hug`：生成含 1 个资源 `res/msg.txt`（12 B）的 HUG2，`total=37877`、`manifest_crc32=cf1a0f69`。
- `hug verify` / `hug info` 输出 `resources: stored=29 raw=29 flags2=0 count=1`。
- `hug unpack` / `hug install` 均还原 `res/msg.txt`（`RES-UNPACK-OK`、`RES-INSTALL-OK`）。
- 测试 fixture：`tools/hug/tests/resapp/`（`bin/hello` 在测试 rootfs 中由 `/bin/statprobe` 提供）。

## 已知边界

- `hug pack` 写 HUG2 资源区为未压缩（`flags2=0`，符合规范）；读取/校验支持 `flags2 bit0` zlib 资源解压。
- 当前内核 `opendir/readdir` 路径返回 `EPERM`，因此 `hug pack` 通过 manifest 的 `resources` 数组显式收集资源（非自动目录扫描）；`hbuild pack` 当前未打包资源文件。
- Ed25519 签名仅支持结构读取与 `unsigned` 报告，尚未做签名生成/验签实现；开发模式允许未签名。
