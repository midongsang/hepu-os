---
title: P0-1 文档校正与 64 位门禁证据（2026-12-02）
status: active
sys_version: 0.63.0
updated: 2026-12-02
owner: status
source_of_truth: null
---

# P0-1 文档校正与 64 位门禁证据

本轮只改文档，不改内核/用户态代码；为确认运行时未回归，重新跑了完整 64 位门禁。

## 文件

- `gate64.txt`：`tools/gate64.sh` 完整输出。
  - `GATE64-SHELL smp=1: PASS`
  - `GATE64-SHELL smp=2: PASS`
  - `GATE64-DESKTOP smp=2: PASS`
  - `GATE64: PASS (serial shell UP/SMP2 + desktop SMP2)`
- `syscall_abi_check.txt`：`python3 tools/gen_syscall_doc.py --check`，`PASS registered=109 semantic=61 external=23 enotsup=25`。
- `check_docs.txt`：`python3 tools/check_docs.py` 输出。

## 复现

```bash
HEPU_GATE_IMG=/tmp/hepu64_p01_docs.img \
HEPU_GATE_BUILD=/tmp/hepu64_p01_docs_build \
HEPU_GATE_RUNDIR=/tmp/hepu64_p01_docs_run \
bash tools/gate64.sh

python3 tools/gen_syscall_doc.py --check
python3 tools/check_docs.py
```

门禁镜像 `/tmp/hepu64_p01_docs.img` 为临时产物，不随仓库提交。  
探针断言位于 `tools/regress/gate64.py`：`[DUP]`、`[SELECT]`、`[TIME]`、UP `[WAIT4]`。
