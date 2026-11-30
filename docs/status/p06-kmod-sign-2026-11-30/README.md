# P0-6：kmod 驱动加载签名校验（2026-11-30）

状态：**QEMU 64 位闭环**。未签名 / 被篡改驱动在 `kmod64_load()` 分配内存、解析 ELF 之前被拒绝；签名驱动可正常加载并执行 `module_init`。门禁 `GATE: PASS`。

## 1. 目标与边界

P0-6 的验收是“未签名驱动被拒绝加载”。本轮把 `kmod load PATH` 从“直接解析 ELF”改为：

1. 先验证模块尾部签名 trailer；
2. 再用 `body_size`（去掉 trailer 的 ELF 长度）做原有 ELF/重定位/`module_init` 流程；
3. 任何缺失、摘要不符、签名不符都返回 `-4`，shell 明确输出 `kmod: signature rejected`。

本轮**没有**实现在线下载路径（P3-3 仍未开始）；闭环的是“下载/拷贝到本地后，加载前的签名闸门”。

## 2. 设计

### 2.1 签名容器

签名 trailer 固定 300 B，追加在 ELF 文件末尾：

| 字段 | 长度 | 说明 |
| --- | --- | --- |
| `magic` | 4 B | `KMSG`（小端 `0x47534D4B`） |
| `version` | 4 B | `1` |
| `sig_len` | 4 B | 固定 `256`（RSA-2048） |
| `digest` | 32 B | `SHA-256(body)`，body = trailer 之前的完整文件 |
| `sig` | 256 B | RSA PKCS#1 v1.5 + SHA-256 签名 |

签名覆盖 `body`，不覆盖 trailer；内核先重算摘要并比对，再验 RSA，避免“只校验签名不校验内容”。

### 2.2 信任锚

- 路径：`/etc/hepu/module_pubkey.der`
- 格式：PKCS#1 `RSAPublicKey` DER（不是 SPKI），RSA-2048；首字节 `0x30`，与 `rsa_parse_public_key()` 现有能力一致。
- 首次加载时读取并解析，按启动周期缓存；文件缺失或解析失败即**全部拒绝**，不存在“无 key 放行”的兼容分支。
- 私钥不进入仓库；签名工具在宿主机使用 `openssl`。

### 2.3 加载顺序

```
shell: ext2_64_read_file(PATH) -> kmod64_load(name, buf, n)
  -> 校验 trailer magic/version/sig_len
  -> SHA-256(body) 与 trailer.digest 常数时间比较
  -> 读 /etc/hepu/module_pubkey.der，解析信任锚
  -> rsa_verify_signature(digest, sig)
  -> size = body_size
  -> 原 ELF 解析 / 重定位 / module_init
```

拒绝发生在 `kmalloc` 之前，未签名模块不会进入模块槽，也不会执行任何模块代码。

## 3. 代码改动

| 文件 | 改动 |
| --- | --- |
| `kernel/arch/x86_64/kmod64.c` | 新增 `kmod_sig_trailer_t`、`kmod_load_trust_anchor()`、`kmod_verify_signature()`；`kmod64_load()` 先验签并把 `size` 收窄为 body 长度；失败返回 `KMOD_ERR_SIGNATURE=-4` |
| `kernel/arch/x86_64/shell64.c` | `kmod load` 对 `-4` 单独输出 `kmod: signature rejected`，与其他加载失败区分 |
| `tools/sign_kmod.py` | 宿主机签名工具：校验 ET_REL/x86-64，调用 `openssl dgst -sha256 -sign`，追加 trailer，可同时导出 PKCS#1 公钥 DER |

## 4. 验证

### 4.1 构建

`make -C kernel/arch/x86_64 -j8`：0 error；`kmod64.c` 无新增 warning（`build64.txt`）。

### 4.2 64 位 QEMU 端到端

测试镜像：`/tmp/p06-ev/build/hepu.img`，UEFI 菜单选 `3. Protection Mode`，串口落 `boot64-protect-serial.txt`。镜像 ext2 根分区注入测试信任锚与三个夹具：

- `/bin/kmodtest.ko`：合法签名；
- `/bin/kmodtestbad.ko`：同一 trailer，ELF body 中间 1 字节翻转；
- `/bin/kmodtestunsigned.ko`：纯 ET_REL，无 trailer。

串口关键行：

```
hepu@os:~$ kmod load /bin/kmodtest.ko
[KMODTEST] signed module init
kmod: loaded, init rc=0
hepu@os:~$ kmod load /bin/kmodtestbad.ko
[KMOD] signature rejected: /bin/kmodtestbad.ko
kmod: signature rejected
hepu@os:~$ kmod load /bin/kmodtestunsigned.ko
[KMOD] signature rejected: /bin/kmodtestunsigned.ko
kmod: signature rejected
```

结论：合法签名模块进入 `module_init`；篡改与未签名模块均被拒绝，且 `module_init` 未执行。

### 4.3 无信任锚失败关闭

同一镜像复制一份并删除 `/etc/hepu/module_pubkey.der`，再次以保护模式加载合法签名模块（`boot64-nokey-serial.txt`）：

```
hepu@os:~$ kmod load /bin/kmodtest.ko
[KMOD] trust anchor missing: /etc/hepu/module_pubkey.der
[KMOD] signature rejected: /bin/kmodtest.ko
kmod: signature rejected
```

结论：缺少信任锚时不做“无 key 放行”，即使模块本身签名合法也拒绝。

### 4.4 门禁

`tools/gate.sh` 输出见 `gate-2026-11-30.txt`。关键行：

```
GATE: PASS
```

## 5. 边界（未宣称闭环）

- 信任锚放在可写 ext2 根分区。能改写 `/etc/hepu/module_pubkey.der` 的主体（raw disk 写权限 / 完整 root）可以替换信任锚；本轮没有安全启动、只读根或内核内嵌不可变公钥。真机发行前应把信任锚放进只读/受度量存储，或改为内核内嵌并走安全启动链。
- 仓库不内置生产私钥或生产公钥。镜像若没有 `/etc/hepu/module_pubkey.der`，`kmod load` 全部拒绝；这是失败关闭，但会让未配置信任锚的开发镜像无法加载模块。
- 无吊销列表、无密钥轮换协议；更换公钥需要替换文件并重启（每启动周期缓存）。
- 本次是 QEMU 64 位验证，不等同真机验证。
- P3-3“驱动在线下载（联网自动匹配安装）”仍未开始；本轮只覆盖下载落盘后的加载闸门。

## 6. 文件

- `boot64-protect-serial.txt`：保护模式完整串口（含三条加载结果）；
- `boot64-nokey-serial.txt`：删除信任锚后加载合法签名模块的拒绝串口；
- `build64.txt`：64 位构建日志；
- `image-build.txt`：测试镜像构建日志；
- `fixtures.txt`：测试公钥、签名模块、篡改模块、未签名模块的 SHA-256 与 trailer 说明；
- `repro.txt`：从生成密钥、编译夹具、签名、注入到 QEMU 命令的复现步骤；
- `gate-2026-11-30.txt`：门禁完整输出。
