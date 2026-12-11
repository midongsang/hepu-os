<div align="center">

<h1>赫普OS</h1>

<p><strong>从零编写的 32/64 位 x86 操作系统</strong><br>
不基于 Linux · UEFI 双内核 · 同一套桌面 · ext2 · TCP/IP</p>

<p><a href="docs/assets/desktop-64-0.68.0.jpg" title="点击查看原图"><img src="docs/assets/desktop-64-0.68.0.jpg" width="860" alt="赫普OS 64 位桌面"></a></p>

<p><sub>64 位桌面 · 1920×1080 · QEMU 实拍（v0.68.0，中文任务管理器）· 点击图片查看原图</sub></p>

<p>
<a href="docs/status/VERSIONING.md"><img src="https://img.shields.io/badge/version-v0.69.1-2ea44f" alt="Version"></a>
<a href="LICENSE"><img src="https://img.shields.io/badge/license-GPL--3.0-blue" alt="License"></a>
<a href="#当前状态"><img src="https://img.shields.io/badge/tested-QEMU-2ea44f" alt="QEMU"></a>
</p>

<p>
<a href="#先看桌面">先看桌面</a>&nbsp;·&nbsp;
<a href="#从源码构建">从源码构建</a>&nbsp;·&nbsp;
<a href="#界面">界面</a>&nbsp;·&nbsp;
<a href="#当前状态">当前状态</a>&nbsp;·&nbsp;
<a href="#文档">文档</a>
</p>

</div>

赫普OS 是一个从固件开始写的 32/64 位 x86 操作系统：自带 UEFI 引导器、内核、图形桌面、
ext2 文件系统和 TCP/IP 协议栈，不基于 Linux。32 位与 64 位各自启动，共用同一套桌面
注册表与绘制路径。

## 先看桌面

三条命令，不编译：

```bash
# 1. 下载仓库和最新 UEFI 镜像
git clone https://github.com/midongsang/hepu-os.git && cd hepu-os && curl -L -o hepu64_uefi.img https://github.com/midongsang/hepu-os/releases/latest/download/hepu64_uefi.img

# 2. 启动到桌面
bash tools/demo.sh --img hepu64_uefi.img

# 3. 启动并截图
bash tools/demo.sh --img hepu64_uefi.img --shot 75
```

需要 `qemu-system-x86` 和 `ovmf`；缺依赖时脚本会打印安装命令。没有 OVMF 时：
`bash tools/demo.sh --img hepu64_single.img --legacy`。

- **双内核，一套桌面。** 32 位 i386 与 64 位 x86_64 分别进入内核，但窗口、Settings、
  终端和中文输入走同一套桌面代码。
- **从固件到桌面。** 引导菜单、加载屏、锁屏、桌面四段连续可见，中间没有黑屏空档。
- **不是只跑个壳。** ext2 读写、TCP/IP、ELF 加载、SMP 和 64 位门禁都有可复现的
  QEMU 证据；TLS 1.2 客户端已有完整握手与加密 GET 证据，并支持 `/cfg/tls-ca.der`
  运行期信任锚。动态 glibc 基础路径已恢复（DYN-04），复杂 `DT_NEEDED`/多库依赖未逐项验收。

## 现在能做什么

