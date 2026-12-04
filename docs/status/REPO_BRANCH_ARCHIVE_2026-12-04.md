# 仓库分支归档（2026-12-04）

## 结论

`main` 保持唯一生产主线，HEAD 为 `a9ee12c`。原先 54 个本地分支中，40 个已并入 `main` 的分支已删除，2 个补丁等价分支随后删除；剩余 9 个含独有提交的分支和 3 个 WIP 存档合并进 `archive/branches-2026-12-04`。

归档分支使用 `git merge -s ours` 逐条合并，只记录历史关系。合并完成时目录树与 `main` 完全一致（同为 `42427a47`），随后只追加了本清单，未改动任何源码。归档分支中的代码改动不会自动出现在 `main`，需要时按提交单独 cherry-pick 或评审。

## 归档内容

| 分支 / 标签 | 提交 | 说明 |
|---|---|---|
| `feat/open05-06-2026-11-26` | `e4219c2` | OPEN-05/06 事件日志与服务监督；仅最后一笔证据文档为独有提交，其余为补丁等价 |
| `feat/tls-e2e-harness-2026-11-25` | `ae3fc5a` | 64 位内核 TLS 端到端测试脚手架，`main` 尚无该目录 |
| `fix/g32-holdscreen-2026-11-17` | `beeb571` | 32 位早期入口按 `0x6010 HLDY` 持屏，保留引导器加载屏 |
| `obs08/inventory` | `78a93c4` | 32 位内核布局敏感点静态排查清单 |
| `obs08/repro` | `ef917ed` | OBS-08 三轮取证结论与复现材料 |
| `obs08/verify-argv` | `34c24ed` | `binfmt_set_argv` 深拷贝修复及 OBS-08 文档；修复部分已有等价补丁 |
| `test/ledger-32-2026-11-18` | `8083553` | 32 位遗留项取证复核 |
| `test/ledger-64-2026-11-18` | `16e9b06` | 64 位加载屏、鼠标解锁与主机测试修复记录 |
| `test/open09-bisect` | `6ac1046` | IRQ 插桩与 OBS-09 二分材料 |
| `wip-2026-12-04-fsmerge` | `6a21694` | P4B 共享 ext2 未完成实现（4 文件，+133/−161） |
| `wip-2026-12-04-service-supervisor` | `43bf38e` | service supervisor 运行时修复与两份证据 |
| `wip-2026-12-04-tls-harness` | `938fdf6` | TLS e2e 脚手架的另一版本（8 文件，+895） |

## 远端分支

清理前 GitHub 上除 `main` 外还有 6 个分支。逐条核对后：

- 已并入 `main`、删除远端引用：`feat/eventlog-system-2026-11-26`、`feat/sec-r1-2026-11-25`、`feat/tls-real-2026-11-25`、`fix/obs06-32bit-frame`、`open02-uhci-diag-2026-11-25`。
- 含独有提交、已归档后删除远端引用：`feat/tls-e2e-harness-2026-11-25`（提交 `ae3fc5a`，已在归档分支中）。
- 当前远端只保留 `main` 与 `archive/branches-2026-12-04`。

## 未归档、继续保留

- `backup-before-rewrite`（`8603b65`）：历史重写前的备份。
- `backup-v2`（`808c6e0`）：第二份历史备份。

这两条是回滚保险，不参与归档，也不建议删除。

## 工作区整理

- 已删除 40 个已并入 `main` 的分支引用。
- 已删除 2 个补丁等价分支：`docs/arm64-realboard-eval`、`feat/lock-switch-2026-11-17`。
- 已移除 32 个干净的空闲 worktree。
- 保留 8 个有未提交内容的 worktree；其中 ext2、service、TLS 三处源码 WIP 已提交并打标签，其余仅剩 `.run/`、`.qemu-logs/`、磁盘取证等未跟踪产物。

## 复查命令

```sh
git log --oneline --graph --decorate -20 archive/branches-2026-12-04
git diff --stat main archive/branches-2026-12-04   # 只应有本清单
git branch -vv
```
