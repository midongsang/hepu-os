---
title: HUG_FORMAT
status: active
sys_version: 0.69.1
updated: 2026-12-28
owner: specs
source_of_truth: null
supersedes: null
---

# `.hug` 应用格式规范

**版本**：V1.0（含 HUG2 §9、HUG3 §10 增补）
**适用**：赫普OS原生应用包格式、安卓端「赫普服务」HUG 安装包

---

## 1. 概述

`.hug`（Hyper User Gear）是赫普OS专属原生应用封装格式，专为微内核架构设计。

设计目标：
- 极致轻量化，去除冗余
- 自带沙盒隔离声明
- 权限完全透明、显式授权
- 防篡改、防植入
- 跨设备统一分发

---

## 2. 文件整体结构

`.hug` 文件为单一二进制归档，结构如下：

```
┌──────────────────────────────────┐ 偏移 0x00
│  MAGIC (4 bytes)  "HUG1"        │
├──────────────────────────────────┤
│  HEADER (固定 64 bytes)          │
│  - version (u16)                │
│  - flags (u16)                  │
│  - manifest_offset (u32)        │
│  - manifest_size (u32)          │
│  - payload_offset (u32)         │
│  - payload_size (u32)           │
│  - signature_offset (u32)       │
│  - signature_size (u32)         │
│  - reserved (32 bytes)          │
├──────────────────────────────────┤
│  MANIFEST (JSON, zlib压缩)       │
│  应用元信息、权限声明、入口      │
├──────────────────────────────────┤
│  PAYLOAD (zlib压缩归档)          │
│  可执行文件、资源、库            │
├──────────────────────────────────┤
│  SIGNATURE (Ed25519签名)         │
│  对 header+manifest+payload 签名 │
└──────────────────────────────────┘
```

### 2.1 MAGIC
固定四字节：`0x48 0x55 0x47 0x31`（ASCII "HUG1"）

### 2.2 flags 位定义
| 位 | 含义 |
|----|------|
| 0 | 系统应用（1=系统级，0=普通） |
| 1 | 要求创变模式权限 |
| 2 | 包含原生可执行代码 |
| 3 | 仅含Web/解释型资源 |
| 4-15 | 保留 |

---

## 3. Manifest 字段说明

Manifest 为 JSON 格式（zlib压缩存储），解压后示例：

```json
{
  "app_id": "com.hepu.example",
  "app_name": "示例应用",
  "version": "1.0.0",
  "version_code": 1,
  "author": "开发者名称",
  "entry": "bin/main",
  "min_os_version": "1.0.0",
  "target_arch": ["x86_64", "aarch64"],
  "permissions": [
    {"name": "internet", "reason": "用于同步数据", "required": true},
    {"name": "camera", "reason": "扫码功能", "required": false},
    {"name": "storage.read", "reason": "读取用户文件", "required": false}
  ],
  "sandbox": {
    "network": "deny",
    "filesystem": "isolated",
    "ipc": "filtered"
  },
  "icons": {
    "192": "res/icon-192.png",
    "512": "res/icon-512.png"
  }
}
```

### 3.1 权限清单（permissions）
每项权限必须声明 `name`、`reason`、`required`。
- `required: true`：用户不授权则应用无法启动
- `required: false`：用户可拒绝，应用需优雅降级

系统预置权限名：
- `internet` — 网络访问
- `camera` — 相机
- `microphone` — 麦克风
- `location` — 位置信息
- `contacts.read` — 通讯录读取
- `sms.read` — 短信读取
- `storage.read` / `storage.write` — 存储读写
- `notifications` — 发送通知
- `background.run` — 后台运行

### 3.2 sandbox 字段
- `network`：`allow` / `deny` / `filtered`
- `filesystem`：`isolated`（仅应用私有目录）/ `shared`（需授权）
- `ipc`：`none` / `filtered` / `allow`

---

## 4. Payload 内容

Payload 为 zlib 压缩的 tar 归档，内部目录结构：

```
/
├── bin/          可执行文件
├── lib/          依赖库
├── res/          资源文件（图片、音频、配置）
├── locales/      多语言资源
└── manifest.json （冗余副本，用于校验）
```

---

## 5. 签名与校验

1. 签名算法：Ed25519
2. 签名范围：MAGIC + HEADER + MANIFEST + PAYLOAD（不含签名字段本身）
3. 开发者公钥内置在 manifest 中，首次安装时用户确认信任
4. 系统应用使用赫普OS官方根密钥签名
5. 安装时校验失败则拒绝安装

---

## 6. 安装流程

1. 读取 MAGIC，校验文件类型
2. 解析 HEADER，解压 MANIFEST
3. 校验签名
4. 展示权限清单，用户逐项授权
5. 解压 PAYLOAD 到应用私有沙盒目录
6. 注册应用到系统应用列表
7. 生成沙盒隔离配置

---

## 7. 与 APK 的区别

| 特性 | .hug | APK |
|------|------|-----|
| 内核适配 | 赫普微内核原生 | Linux/安卓 |
| 沙盒 | 格式级强制声明 | 依赖系统版本 |
| 权限 | 必须声明reason | 可模糊声明 |
| 签名 | Ed25519 | RSA/ECDSA |
| 后台行为 | 默认禁止，需显式授权 | 普遍自启 |
| 包体积 | 精简，无冗余代码 | 含多架构冗余 |

---

## 8. 工具链

项目提供 `hug-sdk/tools/hugtool.py`：
- `hugtool pack <dir> <output.hug>` — 打包
- `hugtool unpack <file.hug> <dir>` — 解包
- `hugtool verify <file.hug>` — 校验签名与结构
- `hugtool info <file.hug>` — 查看manifest信息


---

## 9. `.hug` v2（HUG2，原生工具链格式）

> 2026-12-16 增补。v2 用于 HepuOS 原生工具链（`hbuild pack` / `hug` 工具），
> 保留旧 HUG0（内核加载器格式 `HUG\0`）与 HUG1（本文 §2–§8 发布格式）双读。
> v2 文件**明确分开**存储 manifest、ELF64 可执行体与资源，加载器无需猜测。

### 9.1 头部（固定 64 字节，小端）

| 偏移 | 长度 | 类型 | 字段 | 说明 |
|---|---|---|---|---|
| 0x00 | 4 | char[4] | magic | 固定 ASCII `HUG2`（`48 55 47 32`） |
| 0x04 | 2 | u16 | version | 固定 `2` |
| 0x06 | 2 | u16 | flags | 兼容 HUG1 flags：bit0 系统应用、bit1 要求创变模式权限、bit2 含原生代码、bit3 仅 Web/解释型；bit4–15 保留 |
| 0x08 | 4 | u32 | manifest_offset | manifest 起始文件偏移（8 字节对齐） |
| 0x0C | 4 | u32 | manifest_size | manifest 字节数 |
| 0x10 | 4 | u32 | elf_offset | ELF64 可执行体起始偏移（无 ELF 时为 0） |
| 0x14 | 4 | u32 | elf_size | ELF64 可执行体字节数（无 ELF 时为 0） |
| 0x18 | 4 | u32 | resources_offset | 资源区起始偏移（无资源时为 0） |
| 0x1C | 4 | u32 | resources_size | 资源区存储字节数 |
| 0x20 | 4 | u32 | signature_offset | 签名起始偏移（未签名为 0） |
| 0x24 | 4 | u32 | signature_size | 签名字节数（未签名为 0；Ed25519 签名固定 64 字节） |
| 0x28 | 4 | u32 | header_size | 固定 `64` |
| 0x2C | 4 | u32 | abi_version | 对应 `NATIVE_ABI.md`，当前 `1` |
| 0x30 | 4 | u32 | flags2 | bit0=资源区 zlib 压缩；bit1–31 保留（必须为 0） |
| 0x34 | 4 | u32 | resources_raw_size | 资源区解压后字节数；未压缩时等于 `resources_size` |
| 0x38 | 4 | u32 | manifest_crc32 | 未压缩 manifest JSON 的 CRC32（IEEE） |
| 0x3C | 4 | u32 | reserved | 必须为 0 |

约束：
- 头部后各段按 `manifest → ELF64 → resources → signature` 顺序排列；`elf_offset`、`resources_offset`、`signature_offset` 若大于 0 必须 8 字节对齐且不得越界。
- `flags2` bit0 置位时，`resources_size` 是压缩后长度，`resources_raw_size` 是解压后长度；解压后必须精确等于该值。
- `manifest_crc32` 校验解压后的 manifest JSON 字节；不匹配即拒绝安装。
- v2 的 `signature` 若存在，签名为 Ed25519，覆盖字节范围 `[0, signature_offset)`（头部 + manifest + ELF64 + resources，不含签名字段本身）；开发模式允许 `signature_size=0`，但 `verify` 必须报告“未签名”。

### 9.2 Manifest（JSON，UTF-8）

manifest 存储为**未压缩 UTF-8 JSON**（`manifest_size` 即其字节数），字段继承 HUG1 §3，并增加 v2 必需字段：

```json
{
  "app_id": "com.hepu.example",
  "app_name": "示例应用",
  "version": "1.0.0",
  "version_code": 1,
  "abi": "hepu-elf64",
  "entry": "bin/hello",
  "min_os_version": "0.69.1",
  "target_arch": ["x86_64"],
  "permissions": [],
  "sandbox": {"network": "deny", "filesystem": "isolated", "ipc": "none"}
}
```

- `abi`：`hepu-elf64`（原生/兼容 64 位 ELF）、`web`（仅资源）；v2 原生构建器固定产出 `hepu-elf64`。
- `entry`：应用逻辑入口/展示名；当头部 `elf_size > 0` 时，实际执行头部的 ELF64，manifest 的 `entry` 作为路径/命名约束保留。
- `permissions` 与 `sandbox` 语义同 HUG1 §3，缺省为空数组/拒绝策略；不再强制旧 v1 的 `icons` 字段。

### 9.3 ELF64 段

- 直接存放一个完整 ELF64 x86_64 可执行文件字节，起始文件偏移 `elf_offset`、长度 `elf_size`。
- ABI 判定仍由加载器按 `NATIVE_ABI.md` §1 对 ELF 内容执行，不由 HUG2 头部替代；通常为 `ENV_NATIVE` 原生 ELF 或 `ENV_LINUX_COMPAT` 静态 ELF。
- `hug info` 必须输出 ELF 的 `e_entry`、类型与 ABI 判定结果（原生/兼容）。

### 9.4 Resources 资源区

未压缩资源区为连续记录序列（小端）：

```
u16 name_len
u8  name[name_len]        // UTF-8 相对路径，无 NUL，不允许 ".." 与绝对路径
u32 data_len
u8  data[data_len]
```

- 当 `flags2 & 1` 时整个记录序列先 zlib 压缩后存入 `resources_offset`；解压长度必须等于 `resources_raw_size`。
- 记录名重复、路径越界或总长度与 `resources_size`/`resources_raw_size` 不一致视为格式错误。
- 安装时资源解压到 `/data/apps/<app_id>/` 下对应相对路径；ELF 安装到该目录的 `bin/` 并把 manifest `entry` 映射为启动入口（`hug` v0.2 实现细则）。

### 9.5 兼容读取顺序

加载器/工具读取 `.hug` 时按魔数分派：

1. `HUG\0`（前 4 字节 `48 55 47 00`）→ HUG0 旧内核加载器格式（`tools/mkhug.py`）。
2. `HUG1` → HUG1 发布格式（`hug-sdk/tools/hugtool.py`），行为不变。
3. `HUG2` → 本规范 v2。
4. `HUG3` → 本规范 §10（自 HUG3 增补起；完整分派顺序见 §10.9）。
5. 其他 → 明确拒绝。

不得通过改写旧 HUG0/HUG1 文件来完成升级；v2 读写工具必须保留旧格式回归测试。

### 9.6 与 HUG1 的差异摘要

| 项目 | HUG1 | HUG2 |
|---|---|---|
| 魔数/版本 | `HUG1` / 1 | `HUG2` / 2 |
| manifest | zlib 压缩 JSON | 未压缩 UTF-8 JSON + CRC32 |
| ELF | 混在 zlib payload 里 | 独立 `elf_offset/elf_size` 段 |
| 资源 | zlib tar-like payload | 独立 `resources` 段，可按 `flags2` 压缩 |
| ABI 声明 | 无 | `abi` + 头部 `abi_version` |
| 签名 | 预留/可选 | Ed25519 可选，明确覆盖范围 |

---

## 10. `.hug` v3（HUG3，多文件分块格式）

> 2026-12-26 增补，状态：**部分实现（D1 宿主链路 2026-12-26 已通过：`hug` v0.3.0 HUG3 pack/verify/info/unpack/install/`info --json`、`hbuild` v0.2.0 native pack/assets/release；QEMU 系统内回归、HepuOS D2 启动端与安卓 D3 尚未完成，不宣称完整支持）**。
> HUG3 用于同时服务 HepuOS 本机的 Linux 软件/游戏安装与安卓端「赫普服务」的安装/运行；它保留 HUG0/HUG1/HUG2 的全部读取路径，不通过改写旧包升级。规范方向见 `docs/planning/HEPU_SERVICE_TOOLCHAIN_DIRECTION_2026-12-26.md`。

### 10.1 设计目标与不变量

- **多文件文件树**：包内可含任意数量的普通文件、目录隐含在文件路径中；可执行位随包保存。
- **混合架构**：一个包可同时包含 64 位入口程序与 32 位辅助库/程序（例如 64 位 Xorg + 32 位 xash），由运行端按 manifest 声明的架构选择入口。
- **分块读取**：文件数据按块存储；安装、解包、校验和安卓端运行都只处理当前需要的块，内存占用由块大小决定，不把整包读入内存。
- **大包支持**：偏移和总长度使用 `u64`，不再受 HUG2 的 64MB 单包上限限制；包的实际大小限制由运行端按存储与内存策略决定，而不是格式写死。
- **可选签名**：支持 Ed25519 签名、多签名记录与 `key_id`；未签名包允许用于开发，但安装端与 `hug verify` 必须明确报告“未签名”。
- **无时间戳/所有者字段**：不保存 `mtime`、`uid`/`gid`、`author` 等易变元数据；文件权限只保留可执行位（`0644`/`0755`），使相同输入可重复打包得到相同字节。
- **路径安全**：不允许绝对路径、`..`、反斜杠、NUL、符号链接、硬链接、设备文件或 FIFO；所有路径都相对于安装根目录。

### 10.2 文件整体布局

所有多字节整数均为**小端序（little-endian）**。各段顺序固定：

```
偏移 0x00                文件头 HEADER（固定 96 字节）
                         ↓
manifest_offset          MANIFEST（UTF-8 JSON，未压缩，8 字节对齐）
                         ↓
index_offset             索引 INDEX（"HG3I"，8 字节对齐）
                         ↓
data_offset              DATA（按块顺序连续存放的块数据）
                         ↓
signature_offset         SIGNATURE（可选，8 字节对齐；未签名时该偏移不存在）
                         ↓
                      文件结束（file_size）
```

- `header_size` 固定 `96`；`manifest_offset` 必须 `>= header_size` 且为 8 的倍数（写入器固定写 `96`）。
- `index_offset` 必须为 8 的倍数且 `>= manifest_offset + manifest_size`；两者之间的填充字节必须为 `0`，且填充不超过 7 字节（由写入器紧邻 8 字节对齐生成）。
- `data_offset` 必须为 8 的倍数且 `>= index_offset + index_size`；中间填充规则同上。
- 块数据从 `data_offset` 开始连续存储，无块间对齐要求；`data_size` 为所有 `stored_size` 之和。
- 未签名时 `signature_offset = 0`、`signature_size = 0`，且 `file_size = data_offset + data_size`；签名时 `signature_offset` 必须为 8 的倍数、`>= data_offset + data_size`，中间最多 7 字节零填充，`file_size = signature_offset + signature_size`。
- 文件实际长度必须严格等于 `file_size`，禁止尾部多余字节或截断。

### 10.3 头部（固定 96 字节）

| 偏移 | 长度 | 类型 | 字段 | 说明 |
|---|---|---|---|---|
| 0x00 | 4 | char[4] | magic | 固定 ASCII `HUG3`（`48 55 47 33`） |
| 0x04 | 2 | u16 | version | 固定 `3` |
| 0x06 | 2 | u16 | flags | bit0=含签名；bit1–15 保留，必须为 0 |
| 0x08 | 4 | u32 | header_size | 固定 `96` |
| 0x0C | 4 | u32 | manifest_version | 固定 `1` |
| 0x10 | 8 | u64 | file_size | 整个 `.hug` 文件的字节数 |
| 0x18 | 8 | u64 | manifest_offset | manifest 起始偏移（8 字节对齐） |
| 0x20 | 4 | u32 | manifest_size | manifest 字节数（未压缩） |
| 0x24 | 4 | u32 | manifest_crc32 | manifest 原始字节的 CRC32（IEEE） |
| 0x28 | 8 | u64 | index_offset | 索引起始偏移（8 字节对齐） |
| 0x30 | 8 | u64 | index_size | 索引字节数 |
| 0x38 | 8 | u64 | data_offset | 数据区起始偏移（8 字节对齐） |
| 0x40 | 8 | u64 | data_size | 所有块存储字节数之和 |
| 0x48 | 8 | u64 | signature_offset | 签名区起始偏移；未签名为 0 |
| 0x50 | 4 | u32 | signature_size | 签名区字节数；未签名为 0；否则为 80 的整数倍 |
| 0x54 | 12 | u8[12] | reserved | 必须全部为 0 |

头部约束：

- `flags & 0xFFFE` 必须为 0；`reserved` 非零即视为格式错误。
- 签名状态与 `flags.bit0`、`signature_size` 必须一致：签名时 `flags.bit0=1` 且 `signature_size>0`；未签名时两者都为 0。
- 读取器在分配内存前必须先用 `file_size` 校验实际文件长度、再按各段偏移验证区间不重叠且不越界。

### 10.4 Manifest（HUG3 manifest v1）

Manifest 为**未压缩 UTF-8 JSON 对象**（无 BOM），最大 `1 MiB`；`manifest_crc32` 必须等于原始字节的 CRC32。
未知的普通字段读取器应忽略（向前兼容），但未知的 `runtime`、`session` 或不受支持的架构必须按“不支持运行”处理，不能误启动。

规范示例：

```json
{
  "manifest_version": 1,
  "app_id": "com.hepu.example",
  "app_name": "示例应用",
  "version": "1.0.0",
  "version_code": 1,
  "description": "一个 HUG3 示例包",
  "icon": "res/icon.png",
  "target_arch": ["x86_64", "i386"],
  "runtime": "native64",
  "session": "x11",
  "entry": "bin/example",
  "args": ["--windowed"],
  "min_memory_mb": 256,
  "min_os_version": "0.69.1",
  "permissions": [],
  "sandbox": {"network": "deny", "filesystem": "isolated", "ipc": "none"}
}
```

必需字段：

| 字段 | 类型 | 约束 |
|---|---|---|
| `manifest_version` | 整数 | 固定 `1` |
| `app_id` | 字符串 | 匹配 `^[A-Za-z0-9][A-Za-z0-9._-]{0,127}$`；同一应用源内唯一 |
| `app_name` | 字符串 | 1–128 个 UTF-8 字节；多语言显示名可使用宿主本地化策略覆盖 |
| `version` | 字符串 | 1–64 个 UTF-8 字节，展示版本号（建议 semver，格式不强制） |
| `version_code` | 整数 | `1..4294967295`；同一 `app_id` 必须单调递增，用于更新判定 |
| `target_arch` | 字符串数组 | 非空、不重复；元素取自 `x86_64`、`arm64`、`i386`；表示包内所有可执行/库文件的架构集合，不只是入口架构 |
| `runtime` | 字符串 | 已知值：`native64`（64 位原生 ELF 入口，HepuOS 原生或安卓 arm64 运行层加载）、`linux64`（HepuOS Linux ABI 64 位兼容运行）、`linux32`（HepuOS Linux ABI 32 位兼容运行）、`session-x11`（HepuOS 全屏 X11 会话，等价于 `linux64` + `session=x11`）；其他值读取器明确拒绝 |
| `session` | 字符串 | `none`（无图形，stdout/stderr 或日志）、`display`（共享画布 + 触摸，安卓端使用）、`x11`（HepuOS X11 桌面会话）、`fbdev`（HepuOS fbdev 窗口/全屏）；宿主不支持该值时拒绝启动并给出原因 |
| `entry` | 字符串 | 文件树中的相对路径；必须指向普通文件且带可执行位；`runtime=native64` 时必须是匹配 `target_arch` 的 ELF64；`runtime=linux64/linux32/session-x11` 时必须与对应兼容运行时的入口约定一致 |
| `min_memory_mb` | 整数 | `1..1048576`；安装端用于空间/内存提示，不代替真实分配失败处理 |

可选字段：

| 字段 | 类型 | 说明 |
|---|---|---|
| `description` | 字符串 | 最多 2048 个 UTF-8 字节，可省略 |
| `category` | 字符串 | `app` / `game` / `tool`，缺省 `app`；桌面与软件中心用于分类，不参与权限判定 |
| `icon` | 字符串 | 包内相对路径，必须存在于文件树；建议 PNG，格式由展示端决定；不存在时用默认图标 |
| `requires` | 字符串数组 | 所需系统运行库包名（如 `runtime-x11`、`runtime-32`、`runtime-gl-llvmpipe`）；由 HepuOS 安装/启动端检查，不允许包内文件写入 `/usr` 替代；安卓端忽略未知值但可据此提示不兼容 |
| `args` | 字符串数组 | 最多 32 项，每项最多 1024 字节，禁止 NUL；启动时按原样传参，不经过 shell 展开 |
| `min_os_version` | 字符串 | 1–32 字节；HepuOS 侧最低系统版本（宿主可比较后拒绝），其他宿主可忽略 |
| `min_service_version` | 字符串 | 1–32 字节；安卓「赫普服务」最低版本，仅安卓端解释 |
| `env` | 对象 | 最多 32 个 `字符串→字符串` 项；仅由宿主启动器注入应用进程环境，不允许包内脚本修改全局环境；禁止 NUL |
| `permissions` | 数组 | 语义同 HUG1 §3.1（每项 `name`/`reason`/`required`）；缺省 `[]`；不因包声明自动获得系统权限 |
| `sandbox` | 对象 | 语义同 HUG1 §3.2；缺省为 `{"network":"deny","filesystem":"isolated","ipc":"none"}` |

兼容说明：HUG2 时代安卓侧 manifest 使用的 `name_zh` 在 HUG3 中统一为 `app_name`；读取器可在 `app_name` 缺失时把 `name_zh` 作为回退别名接受，但 **HUG3 写入器必须输出 `app_name`**。`target_arch` 统一使用 `arm64`（与 HUG2 安卓包一致），不写 `aarch64`。

### 10.5 索引（`HG3I`）与文件树

索引位于 `index_offset`，长度 `index_size`，必须为 8 字节对齐起点。结构如下（所有整数小端）：

**索引头（24 字节）**

| 偏移 | 长度 | 类型 | 字段 | 说明 |
|---|---|---|---|---|
| 0x00 | 4 | char[4] | magic | 固定 ASCII `HG3I`（`48 47 33 49`） |
| 0x04 | 4 | u32 | file_count | 普通文件数（1..65535） |
| 0x08 | 4 | u32 | block_count | 数据块总数（0..1000000） |
| 0x0C | 4 | u32 | path_blob_size | 后面路径字节区的总长度（1..16777216） |
| 0x10 | 4 | u32 | index_flags | 必须为 0 |
| 0x14 | 4 | u32 | reserved | 必须为 0 |

**FileEntry[file_count]（每项 32 字节，紧随索引头）**

| 偏移 | 长度 | 类型 | 字段 | 说明 |
|---|---|---|---|---|
| 0x00 | 2 | u16 | path_len | 该文件路径在路径区中的字节数（1..4096） |
| 0x02 | 2 | u16 | flags | bit0=可执行；bit1–15 必须为 0 |
| 0x04 | 4 | u32 | first_block | 首块在块表中的下标；空文件时表示下一块的起始位置（0..block_count） |
| 0x08 | 4 | u32 | block_count | 该文件的块数；空文件为 0 |
| 0x0C | 4 | u32 | reserved | 必须为 0 |
| 0x10 | 8 | u64 | size | 未压缩文件字节数（必须等于其所有块 `raw_size` 之和） |
| 0x18 | 4 | u32 | crc32 | 完整未压缩文件字节的 CRC32；空文件为 0 |
| 0x1C | 4 | u32 | reserved2 | 必须为 0 |

**BlockEntry[block_count]（每项 24 字节，紧随文件表）**

| 偏移 | 长度 | 类型 | 字段 | 说明 |
|---|---|---|---|---|
| 0x00 | 8 | u64 | offset | 相对 `data_offset` 的起始偏移（块连续排列，块 0 为 0） |
| 0x08 | 4 | u32 | stored_size | 数据区中存储字节数 |
| 0x0C | 4 | u32 | raw_size | 解压后字节数 |
| 0x10 | 4 | u32 | flags | bit0=zlib 压缩；bit1–31 必须为 0 |
| 0x14 | 4 | u32 | crc32 | 解压后原始块字节的 CRC32 |

**路径区（path_blob）**：按文件表顺序拼接的 UTF-8 路径字节，不带 NUL；第 `i` 个文件的路径为 `path_blob[sum(path_len[0..i-1]) : +path_len[i]]`。
`index_size` 必须严格等于 `24 + file_count * 32 + block_count * 24 + path_blob_size`。

文件树与路径规则：

- 路径必须是相对路径，以 `/` 分隔；禁止前导 `/`、尾部 `/`、空段、`//`、`.`、`..`、反斜杠 `\`、NUL。
- 单个路径最多 4096 字节；单段最多 255 字节；文件总数最多 65535；目录由文件路径隐含，不单独存目录项，空目录不保留。
- 路径在规范化后必须唯一；不得出现“某文件路径同时是另一文件路径的目录前缀”的冲突（例如已有 `a` 文件，就不能有 `a/b`）。
- 读取器/安装器按路径建立目录时，目录权限使用 `0755`；文件有可执行位用 `0755`，否则 `0644`。
- HUG3 v1 不支持符号链接、硬链接、设备节点、FIFO、套接字和稀疏文件；遇到未知 `flags` 或越界路径直接判定格式错误。
- 文件表的 `first_block + block_count` 不得超过 `block_count`；同一文件的块在块表中必须连续，且块表按文件顺序无间隙排布（空文件不占块）。

### 10.6 数据块与压缩

- 每个文件按顺序切分为一个或多个块；每个块 `raw_size` 为 `1..4194304` 字节（4 MiB 硬上限；写入器建议按 1 MiB 切块）；空文件不占块。
- 块表按文件顺序连续排列，`offset` 必须严格连续：`block[0].offset = 0`，`block[i].offset = block[i-1].offset + block[i-1].stored_size`，最后一块结束位置等于 `data_size`。
- `flags.bit0 = 0`：块数据为原始字节，`stored_size` 必须等于 `raw_size`。
- `flags.bit0 = 1`：块数据是一个 zlib 流（RFC 1950，允许 zlib 包装、deflate 压缩）；解压后长度必须精确等于 `raw_size`，且 `stored_size` 必须小于 `raw_size`（压缩后不变小则写入器必须存原始块）；解压器必须在超过 `raw_size` 时立即中止并拒绝该包，不能无界解压。
- 每个块的原始字节 CRC32 必须等于 `BlockEntry.crc32`；完整文件按文件顺序拼接所有块后，其 CRC32 必须等于 `FileEntry.crc32`。
- 读取器可以按块随机读取，但校验必须覆盖全部块后才能把安装标记为完成；块缺失、顺序错乱、重叠或越界都是格式错误。

### 10.7 签名区

签名区位于 `signature_offset`，长度为 `signature_size`：

- 未签名：`flags.bit0 = 0`、`signature_offset = 0`、`signature_size = 0`。
- 已签名：`flags.bit0 = 1`、`signature_offset` 为 8 字节对齐且 `signature_offset - (data_offset + data_size) ≤ 7`（中间填充字节必须为 0）；`signature_size = 80 * n`，`n` 为 `1..8`。
- 每个签名记录固定 80 字节：

| 偏移 | 长度 | 类型 | 字段 |
|---|---|---|---|
| 0x00 | 16 | u8[16] | key_id：Ed25519 原始 32 字节公钥的 SHA-256 前 16 字节 |
| 0x10 | 64 | u8[64] | Ed25519 签名值（raw 64 字节） |

- 所有签名记录都覆盖字节范围 `[0, signature_offset)`（文件头 + manifest + 索引 + 块数据 + 填充零），不包含签名区自身。
- 同一包内的 `key_id` 不得重复；验证器只要有一个签名能用受信任公钥验证通过即视为已验签；没有受信任公钥时只能报告“已签名，但未验证（无受信任密钥）”，不能显示为已验签。
- 公钥来源：宿主本地信任库，或应用源 `repo.json` schema 2 顶层 `keys` 映射（`key_id → base64(32 字节公钥)`）；仅凭 HTTPS 传输不替代签名信任，未签名包不得伪装为已签名。

### 10.8 安装与启动语义

1. **格式校验**：读取头部并核对 `magic`/`version`/`file_size`/各段偏移与对齐；校验 manifest CRC32、JSON 字段和索引结构/路径安全。
2. **完整性校验**：校验所有块的 `raw_size`/`stored_size`/CRC32 与文件 CRC32；如声明签名，按 §10.7 用受信任公钥验签；任何失败都不能进入已安装状态。
3. **空间检查**：安装前检查至少 `sum(file.size) + 索引/元数据开销` 的可用空间（运行端可留安全余量）；数据不足时明确提示，不能装到一半才失败。
4. **事务安装**：在临时 staging 目录展开文件树（或按文件按需展开），确认全部成功后原子替换到 `/data/apps/<app_id>`（HepuOS）或安卓应用私有目录；失败清理 staging；保留既有配置/存档目录（HepuOS 为 `/cfg/<app_id>`）的语义与 HUG2 一致。
5. **启动检查**：安装成功不代表本机能运行：启动前检查 `runtime`、`session`、`target_arch`、`entry` 存在且可执行，以及入口架构与宿主匹配；不匹配时拒绝启动并说明原因（例如安卓端只接受 `runtime=native64`、`session=none/display`、`target_arch` 含 `arm64` 的入口，拒绝 `session=x11`、x86_64 入口以及 Linux 兼容运行时；HepuOS 按 `native64`/`linux64`/`linux32`/`session-x11` 路由到原生加载或 Linux 兼容/X11 会话）。`requires` 未满足时给出缺失运行库名，不静默失败；HepuOS 的 `hepkg` 只负责安装和登记，实际会话拉起由桌面/会话管理器负责。
6. **执行参数**：工作目录为安装根目录；`args` 按数组原样传递；不进行 shell 展开；环境变量与权限按宿主沙盒策略决定，格式本身不授予额外系统权限。

### 10.9 兼容读取顺序与迁移规则

读取器按前 4 字节分派：

1. `HUG\0` → HUG0。
2. `HUG1` → HUG1。
3. `HUG2` → HUG2（§9）。
4. `HUG3` → 本节 HUG3。
5. 其他 → 明确拒绝并报告未知魔数。

迁移规则：

- 旧包不重写；HUG2 的读取、安装、运行路径长期保留回归样本；HUG3 新增魔数/版本，不复用或改变 HUG2 字段语义。
- P1 实现完成后，HUG3 写入默认值切换必须同时通过 HepuOS `hug`/`hepkg` 与安卓「赫普服务」两端的 HUG2 回归、HUG3 新测试与真机证据；在此之前写入器可显式请求 HUG3，但不得把未验证的默认切换称为已完成。
- `hug`/`hbuild` 的版本号与 HUG 格式支持矩阵由工具链文档维护；hepu-service 使用官方固定版本工具，不再维护复制的 `hug.c` 分叉。

### 10.10 硬性限制与拒绝条件（v1）

| 项目 | 上限/规则 |
|---|---|
| 头部 | 固定 96 字节；`reserved`、保留 flags 必须为 0 |
| Manifest | ≤ 1 MiB；UTF-8 无 BOM；必需字段齐全；`manifest_crc32` 正确 |
| 索引 | ≤ 64 MiB；`magic = HG3I`；`index_flags = reserved = 0` |
| 文件数 | 1..65535 |
| 块数 | 0..1000000 |
| 路径区 | ≤ 16 MiB；单路径 ≤ 4096 字节；单段 ≤ 255 字节 |
| 单块 | `raw_size` 1..4 MiB；`stored_size` 不得大于 `raw_size`（压缩块必须严格小于） |
| 文件大小 | `u64`；由块大小累计；不设 64MB 总包上限 |
| 签名记录 | 1..8 条，每条 80 字节；`key_id` 不重复 |
| 未知字段 | Manifest 未知普通字段忽略；未知 runtime/session/arch 拒绝启动；未知结构 flags 拒绝解析 |

任何以下情况必须拒绝包或拒绝安装（错误信息需可定位到字段/偏移）：截断或尾部多余字节、越界/重叠/未对齐、CRC 不匹配、路径越界或重复、块顺序/大小不一致、压缩流超限、签名无效、必需 manifest 字段缺失或非法、`entry` 不存在或架构不匹配、文件数/块数/大小超过上限。

### 10.11 与 HUG2 的差异摘要

| 项目 | HUG2 | HUG3 |
|---|---|---|
| 魔数/版本 | `HUG2` / 2 | `HUG3` / 3 |
| 头部 | 64 字节 | 96 字节（增加 `file_size`、`manifest_version`、`index_offset/size`、`data_offset/size`） |
| Payload | 单个 ELF64 段 + resources 段 | `HG3I` 索引 + 文件树 + 分块数据区 |
| 文件数/架构 | 单 ELF；单架构 | 多文件；`target_arch` 可含 `x86_64`/`arm64`/`i386` 混合 |
| 资源压缩 | 整个 resources 区可 zlib | 每块独立选择原始/zlib，按块随机读取 |
| 大小上限 | 单包 ≤64MB | 不设 64MB 格式上限；按块处理，块 ≤4MiB |
| 元数据 | manifest + ELF + resources | manifest v1（新增 `description/icon/version_code/runtime/session/min_memory_mb` 等规范字段） |
| 文件权限 | 安装器统一处理 | 每个文件保存可执行位；目录 0755，普通文件 0644 |
| 签名 | 可选 Ed25519 单段（覆盖 `[0, signature_offset)`） | 可选 1..8 条 `{key_id, Ed25519}` 记录，覆盖 `[0, signature_offset)` |
| 时间戳/所有者 | 无 | 无（确定性打包） |
| 读取兼容 | 保留 HUG0/HUG1 | 保留 HUG0/HUG1/HUG2，新增 HUG3 分派 |

### 10.12 工具与应用源衔接（P1 实现约定）

- `hug`：`pack` 生成 HUG3、`unpack` 按文件树解开、`info` 输出 manifest/文件数/架构/块数/大小/签名状态、`verify` 校验头/索引/CRC/路径安全/可选签名、`install` 走 §10.8 事务；`hug info --json` 输出的元数据供应用源生成使用（`format`、`app_id`、`name`、`version`、`version_code`、`arch`/`target_arch`、`session`、`entry`、`description`、`sha256`、`size`）。
  **打包入口选择**：`hug pack <dir> <out.hug>` 读取 `<dir>/manifest.json`；manifest 含 `"manifest_version": 1` 时写 HUG3，不含该字段时保持 HUG2 兼容行为；HUG3 写入器必须保留/输出 `manifest_version: 1`，读取器不得把字段忽略后按 HUG2 误处理。
- `hbuild`：`pack` 支持把多文件构建产物与资源清单放入 HUG3；`release` 编排 build → pack → verify → 计算 sha256/size → 输出 `repo.json` schema 2 条目。当前已实现 **native** HUG3 目标（`assets`、`release`、`info --json` 联动）；`--target android-arm64` 暂时保持 HUG2，HUG3 与共用写出器属 D3 计划。
- 应用源 `repo.json` schema 2 只做兼容性扩展（新增 `format`、`version_code`、`target_arch`、`category`、`requires`、`signature`/`keys` 等），schema 1 继续可读；安装包完整性哈希 `sha256`/`size` 由应用源索引给出（不放在会被自身哈希覆盖的 manifest 内）；`update.json` 仍属于安卓服务自身更新，不进入 HUG 格式规范。
- 当前 HUG3 处于**部分实现**状态：宿主侧 `hug`/`hbuild`/`hepkg` 的 HUG3 主路径已实现并通过宿主烟雾/负向探针（证据见 `docs/status/DEV_D1_HUG3_TOOLCHAIN_2026-12-26.md`），但 QEMU 系统内自举与安装启动、HUG2 完整回归、HUG3 写入压缩、Ed25519 验签、D2 启动端（`session-x11`/`requires`/桌面入口）和安卓 D3 尚未完成，不把“两端完整支持 HUG3”写成已实现能力。

> 2026-12-28 对照工具源码抽查：HUG3 文件头 96 字节、索引魔数 `HG3I`、`version=3` 与 `tools/hug/hug3_impl.inc`（`HG3I` 构造/校验）、`tools/hug/hug.c`（`HUG_VERSION_STR "0.3.0"`）、`tools/hbuild/hbuild.c`（`HB_VERSION "0.2.0"`）一致；§10.12 提及的系统内回归/未完成项（未压缩块写入、无 Ed25519 验签、HUG2 `info --json`、D3 安卓 HUG3）仍按“未完成”口径。
