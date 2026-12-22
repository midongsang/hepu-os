---
title: "仓库分支归档与快照标签索引（2026-12-23）"
status: active
updated: 2026-12-23
owner: status
---

# 仓库分支归档与快照标签索引

## 结论

仓库长期只保留 `main` 一条分支。已合并的功能分支直接删除；不再继续开发、但需要保留提交现场的历史分支改为带注释的只读快照标签，统一放在 `archive-snapshots/` 下。

2026-12-23 清理时，`main` 为 `76f66b32022c72e452b63ee32e64995c9e1be848`，本地与远端分支均只剩 `main`。原先 5 条归档/备份分支已转成标签并删除，旧提交仍可通过标签定位。

## 快照标签清单

| 标签 | 原分支 | 指向提交 | 内容 / 保留原因 |
|---|---|---|---|
| `archive-snapshots/branches-2026-12-04` | `archive/branches-2026-12-04` | `f0b02c513b97c7dc0bdbdb8abdbbb6ad1552b6bb` | 2026-12-04 分支清理归档，包含当时未并入主线的历史提交关系与归档说明；只作历史查询，不并入 `main` |
| `archive-snapshots/dnet-2026-11-17-wip` | `archive/dnet-2026-11-17-wip` | `b6e91b845a603fc42ac317dc41219d1bc7d4469d` | 旧 32 位 DHCP 请求重传/T2 REBINDING 与 TCP 重传 WIP；当前 64 位实现已另有状态机，旧 WIP 不直接合并 |
| `archive-snapshots/smp2-swap-experiments-2026-12-13` | `archive/smp2-swap-experiments-2026-12-13` | `bd65073c82354fd8e0ff69ddac4a576ead19d22d` | SMP2 swap 根因定位前的实验与首坏页 PMM/映射取证现场；作为历史诊断存档 |
| `archive-snapshots/backup-before-rewrite` | `backup-before-rewrite` | `8603b657c74004f6e35b2e741defbc95fdbf7f13` | 历史重写前的 v0.58.0 时期备份，用于回滚/对照，不参与主线开发 |
| `archive-snapshots/backup-v2` | `backup-v2` | `808c6e00fa06e6df469c62e6e9f1d9ba20c94773` | 历史重写后的第二份备份，用于回滚/对照，不参与主线开发 |

## 使用方式

查看某个快照的提交与差异：

```sh
git show --stat archive-snapshots/branches-2026-12-04
git log --oneline --decorate -10 archive-snapshots/branches-2026-12-04
```

需要检出只读工作区时使用 detached HEAD 或临时 worktree：

```sh
git worktree add --detach ../hepu-archive archive-snapshots/smp2-swap-experiments-2026-12-13
```

这些标签**不是待合并分支**。如果归档中某个修复或文档仍有价值，应按单个提交评审后 cherry-pick 或重新实现，不把整条旧快照合并进 `main`。

## 后续分支处理规则

1. 功能分支合并并验证后，直接删除分支，提交保留在 `main` 历史中。
2. 不再开发但需要留档的 WIP/实验/历史备份，打 `archive-snapshots/<名称>` 带注释标签并登记到本索引，随后删除分支。
3. 标签名称不复用、不移动；如需继续开发，从标签新建普通分支，完成后按规则 1 处理。