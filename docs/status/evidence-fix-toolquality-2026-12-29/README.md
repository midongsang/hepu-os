---
title: "修复证据：OPEN-TOOL-QUALITY-01 code_quality.py 限定 64 位源清单并拆分硬规则/趋势（2026-12-29）"
status: active
sys_version: 0.69.1
updated: 2026-12-29
owner: quality
source_of_truth: tools/code_quality.py, kernel/arch/x86_64/Makefile
---

# 修复证据：`OPEN-TOOL-QUALITY-01`（P3，`code_quality.py` 噪声过高、不能直接作门禁）

## 1. 问题与根因

- 旧 `tools/code_quality.py` 用 `os.walk("kernel")` 扫描全部 `kernel/**/*.c`（含 32 位历史源码、旧路径与未编入文件），且只是逐行粗字符串匹配：注释/字符串里的 `strcpy(`、声明/定义 `char *strcpy(...)`、`#define`/数组大小/常量表/结构体初值里的 `0x...` 全部计入。
- 本轮复现旧版输出：魔法数字 2739、缓冲区溢出风险 459、TODO/FIXME 18、总计 3216；大量异常来自未编入 64 位的文件与注释/常量误报，无法区分可阻断硬规则与趋势参考，不能作为门禁。
- 审计要求：限定到 64 位 `kernel/arch/x86_64/Makefile` 实际编入清单（含 vpath 解析），消除注释/宏/常量误报，拆成可门禁硬规则与仅供参考趋势报表。

## 2. 修复内容

- `tools/code_quality.py` 重写为：
  - 从 `kernel/arch/x86_64/Makefile` 解析 `C_SOURCES`（支持 `$(KERNEL_DIR)`/`$(ARCH_DIR)`/`$(PROJECT_ROOT)` 变量展开与 `vpath %.c` 目录回退），当前解析出 188 个唯一 C 文件、0 缺失；不再扫描 32 位/历史未编入源码。
  - 实现 C 词法级 `split_code_comments()`：同时生成 `code_only`（去注释/字符串，保留行号）与 `comments_only`（只保留注释），按行精确区分代码与注释/字符串。
  - 拆分输出：
    - **硬规则（可阻断，发现即返回 1）**：`gets`/`sprintf`/`vsprintf` 无条件不安全调用（排除 `char *strcpy(...)`/`extern ...` 声明定义）；当前 64 位源码 0 命中，硬规则可作门禁。
    - **趋势参考（不阻断）**：逻辑表达式（if/while/for/switch/case/比较/&&/||）中的 4 位以上十六进制魔法数字候选，过滤预处理行、`const` 声明、数组下标、类型声明初值、全 F 掩码、0/1/0xFFFFFFFF 与二次幂掩码；`strcpy`/`strcat` 等 legacy 危险字符串族调用；注释中的 `TODO`/`FIXME`/`XXX`（不再把字符串里的字样算入）。
  - 输出按类别给出命中数和 Top 文件；`-v` 输出逐条明细；未知参数返回 2。
- 未改内核/用户态/UEFI 源码，未触碰 WIP；`python3 tools/code_quality.py` 保持原命令入口兼容。

## 3. 验证

- 真实仓库（基线 `de7eaea8` 当前工作区，含未被扫入的 32 位文件；脚本只扫 64 位 188 文件）：
  - 旧版：`魔法数字 2739 / 缓冲区风险 459 / TODO 18 / 总计 3216`（`before.txt`）。
  - 新版：`硬规则 0 / 魔法趋势 151 / 危险字符串趋势 28 / TODO 1 / 趋势合计 180`，`rc=0`（`after.txt`）；Top 文件见输出，例如魔法 `gfx64.c 39`、`syscall64_full.c 27`、`hs_text_utf8.c 21`，危险字符串 `services.c 12`、`kunit_fs.c 5`、`ext2_64.c 4`，TODO 仅 `hsservices.c 1`。
  - `-v` 输出 222 行逐条明细（`after-verbose.txt`）；从 `/tmp` 以绝对路径运行输出一致（cwd 无关）。
- 合成隔离测试树 `/tmp/cq-test`（2 个 C 文件，其中一个通过 Makefile 的 `vpath %.c` 以 basename `b.c` 解析）：
  - 正常文件含注释/字符串 `strcpy(... "TODO sprintf(")`、`const 0xDEADBEEF`、`char *sprintf(...)` 声明、`if (x == 0x12345678)`、`strcpy(buf,"ok")`、`0x80000000`：硬规则 0、魔法 1、危险字符串 1、TODO 1、`rc=0`（`synth-no-hard.txt`）。
  - 把 `b.c` 改为 `char *gets(char *s); char b[4]; gets(b);`：声明不误报、真实调用命中 `硬规则 1`、`rc=1`（`synth-hard-hit.txt`）。
- 纯开发工具，不进入内核/用户态/UEFI 构建，未重建镜像/QEMU；未跑 32 位/真机/未 push。

## 4. 证据文件

- `code-quality-fix.diff`：`HEAD` 到新 `tools/code_quality.py` 的差异。
- `before.txt` / `after.txt` / `after-verbose.txt`：真实仓库修复前后输出与明细。
- `synth-no-hard.txt` / `synth-hard-hit.txt`：合成隔离测试树正常/硬规则命中输出。
- `build-summary.txt`：命令、源清单/输出摘要与脚本哈希。

## 5. 状态与边界

- `OPEN-TOOL-QUALITY-01` 已关闭（P3）；关闭后 2026-12-28 分区实际余 0 个 P1/P2 + 3 个 P3（含 1 个 drvupd WIP 旁路项 `OPEN-HYG-STATIC-DRVUPD-01`）。
- 硬规则当前仅含 `gets/sprintf/vsprintf` 无条件调用（0 命中）；`strcpy`/`strcat` 的 28 处 legacy 调用仍是趋势项（未确认越界，按约定不伪装成已修），魔法数字 151 处也是趋势项；后续如需把 `strcpy`/`strcat` 升级为硬规则，需先清理或显式 allowlist。
- 未改产品代码；未重建镜像/QEMU/未跑 32 位/真机/未 push；主工作区 drvupd WIP 与 `docs/README.md` 保持未暂存未提交。
