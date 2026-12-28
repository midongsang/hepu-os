# docs 全量文件清点与通读记录（2026-12-28）

> 触发：用户要求“先读完文档里所有的文件”。本轮只读清点/校验 `docs/` 全目录，未改产品源码、未动 WIP、未重跑 QEMU。

## 1. 全量清点

- `docs/` 共 **5355 个文件，282.76 MB**；逐文件记录路径/大小/SHA-256 到临时清单 `/tmp/docs_all_inventory.tsv`（未入库）。
- 按类型：Markdown **583 个（7.83 MB）**、txt 1803、png 1618、log 876、json 123、jpg 82、out 53、py 41、csv 23、tsv 15、sh 14、无扩展名 18、gif 2，其余为 `.ssdt/.aml/.ser/.sha256` 等证据文件。
- Markdown 状态分布：`active` 178、`frozen` 80、`historical` 36、`completed` 10、`verified` 10、`verified-qemu` 2、`archived` 2、其他状态 5、无 frontmatter 260（多为 `docs/status/evidence-*/README.md` 等取证说明）。分区体量：architecture 22 份/0.55 MB、design 30/0.28 MB、specs 6/0.09 MB、guides 7/0.12 MB、boot 5/0.07 MB、security 7/0.06 MB、audit 6/0.06 MB、planning 51/1.02 MB、status 387/2.57 MB、history 61/2.99 MB、根索引 1/0.03 MB。

## 2. 本轮阅读/核对方式

1. **全部 583 个 Markdown** 逐文件解析：frontmatter 状态/标题/更新时间、全部一二级标题、命中开发约束关键词（必须/禁止/不得/红线/约束/规则/验收/门禁/DoD/严禁/底线/准则等）的原文行；连同上一轮已全文精读的 architecture/guides/specs/security/当前 planning 及 `OPEN_BUGS.md`/`ROADMAP.md` 顶部现行约束。
2. **全部 3565 个文本类文件（约 42.8 MB）** 程序化扫描空文件、UTF-8 异常及 `PANIC-`/`KUNIT-FAIL`/`RESULT: FAIL`/`GATE: FAIL` 等失败标记；82 个文件命中，均属历史/取证记录（如旧轮失败日志、`OPEN_BUGS_HISTORY`、计划中的验收条件），未据此新登记当前缺陷。
3. **全部 1702 个图片文件** 做文件头/尺寸基本完整性校验：1684 个文件头正常；18 个扩展名 `.png` 实为 WebP（见 §3）。
4. 索引/规则一致性沿用文档门禁：`docs/README.md` 声明唯一事实源为 `VERSIONING.md`/`ROADMAP.md`/`SYSCALL_ABI.md`；状态/历史按 frontmatter `status` 分区；源码事实以 `OVERVIEW.md`/`KERNEL.md` 与源码为准，`DESIGN.md` 是设计原则/目标叙述。

## 3. 新发现（文档资产）

`OPEN-HYG-DOCIMG-01`（P3）：18 个 `.png` 文件实际是 WebP 容器：`docs/assets/cursors/c0.png`…`c16.png` 共 17 个（`RIFF…WEBP`，光标源图；`tools/gen_modern_cursor.py` 经 PIL 按内容识别可读，因此不改工具暂不影响生成），以及 `docs/status/evidence-hbuild-android-arm64-2026-12-25/real-device-helloandroid-success.png`（`RIFF…WEBPVP8`）。风险：按扩展名分发的文档查看器/图片归档/严格 `*.png` 检查可能拒收或显示异常；未修改源资产，建议后续批量转真 PNG 或改扩展名并同步引用/生成脚本。详见 `OPEN_BUGS.md` 同名条目。

## 4. 边界（如实说明）

- 未逐张目视 1702 张截图，仅做文件头/基本完整性校验；未逐行阅读 876 个历史 `.log` 原始串口（已做失败标记/空文件扫描）；历史 `docs/history/` 与 `docs/status/evidence-*/` 的旧计划/旧失败记录不当作现行约束。
- 现行约束入口已确认：`CONTRIBUTING.md`、`docs/security/BUG_FIX_GUIDELINES.md`、`docs/architecture/DESIGN.md`、`ROADMAP.md`、`OPEN_BUGS.md`、`VERSIONING.md`、`SYSCALL_ABI.md`、`docs/guides/BUILD.md`、`docs/security/OPEN_SOURCE_POLICY.md`、`TRADEMARK.md`、`SECURITY.md` 及各 `docs/status/P*` 整改约束。