# P3-2：`hbuild` / `hug` 系统内自编译与自运行（已通过）

> 日期：2026-12-17　｜　结论：P3-2 完成。
> 真实 QEMU 串口证据：`serial_p32_selfhost_x265.txt`；脚本：`tools/probes/p32_gate.sh`。

## 目标

在 HepuOS 系统内先用 `hepu-cc` 编译 TinyCC 源码生成 `tcc.stage2`，再用 `tcc.stage2` 重新编译原生 `hug` 与 `hbuild`，把产物写入 `/usr/bin/hug`、`/usr/bin/hbuild` 并直接执行完整构建/打包/安装/运行链路。

## 结果（x265）

```text
P32-START
P32_TCC_BUILD_RC=0
tcc version 0.9.28rc (x86_64 Linux)
P32_TCC_VERSION_RC=0
P32_HUG_BUILD_RC=0
hug 0.2.0
P32_HUG_VERSION_RC=0
P32_HBUILD_BUILD_RC=0
hbuild 0.1.0
P32_HBUILD_VERSION_RC=0
P32_HUG_VERIFY_RC=0          # hug verify legacy_hug0.hug
P32_INIT_RC=0                # hbuild init hello
P32_BUILD_RC=0               # size=11080 fnv1a64=d1a4cfbb6d15febc
P32_RUN_RC=0                 # HELLO-NATIVE-OK
P32_PACK_RC=0                # HUG2 PACK OK manifest_crc32=e6058db3
P32_PACK_VERIFY_RC=0         # HUG2 VERIFY OK
P32_INSTALL_RC=0             # app_id=com.hepu.hello
P32_INSTALLED_RUN_RC=0       # HELLO-NATIVE-OK
P32-DONE
```

关键验证：

- `tcc.stage2`（由系统内 bootstrap `hepu-cc` 编译）成功重新编译 `tools/hug/hug.c` 与 `tools/hbuild/hbuild.c`。
- stage2 编译出的 `hug 0.2.0` 与 `hbuild 0.1.0` 均可在系统内直接执行；`hug verify` 读取 HUG0 legacy 包通过。
- 重新编译的 `hbuild` 完成 `init/build/run/pack`，构建指纹仍为 `size=11080 fnv1a64=d1a4cfbb6d15febc`，运行输出 `HELLO-NATIVE-OK`。
- `hbuild pack` 生成的 HUG2 `build/hello.hug` 经重新编译的 `hug verify/install` 后，安装入口 `/data/apps/com.hepu.hello/bin/hello` 输出 `HELLO-NATIVE-OK`。
- 串口无 `PANIC` / `ENOSYS` / `UNMAPPED`。
