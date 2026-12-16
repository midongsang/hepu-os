---
title: HUG_FORMAT
status: active
sys_version: 0.69.1
updated: 2026-11-01
owner: specs
source_of_truth: null
supersedes: null
---

# `.hug` 应用格式规范

**版本**：V1.0
**适用**：赫普OS原生应用包格式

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
4. 其他 → 明确拒绝。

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
