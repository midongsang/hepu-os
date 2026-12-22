---
title: "P1-4 执行结果：LICENSE 与开源/分发政策对齐（2026-12-21）"
status: active
updated: 2026-12-21
owner: status
---
# P1-4 执行结果：LICENSE 与开源/分发政策对齐（2026-12-21）

对应整改项：`docs/planning/EXTERNAL_REVIEW_REMEDIATION_2026-12-21.md` 第 4 条（P1-4）。

## 改动

- `LICENSE` 替换为 GNU GPLv3 标准全文（35,147 B，系统 `/usr/share/common-licenses/GPL-3`
  同源，md5 `d32239bcb673463ab874e80d47fae504`），删除原 62 行自制摘要及
  “HEPU OS ADDITIONAL TERMS”。
- 附加条款拆分并改成非许可条款：
  - `TRADEMARK.md`：项目名称/Logo 使用边界，明确 GPLv3 不授予商标权；
  - `NOTICE`：版权、仓库地址、第三方组件许可（stb_image、字体、pinyin-data）及
    “来源标注请求不是 GPL 条件”的说明；
  - 旧“不得移除隐私沙盒”改为技术安全目标，明确不是 GPLv3 使用限制；
  - 旧“商业预装需申请商业授权”改为：GPLv3 允许商业分发，履行许可义务即可；商标、
    官方认证、闭源组件另行签约，且不得限制 GPL 权利。
- `docs/security/OPEN_SOURCE_POLICY.md` 改写为 V1.1（生效 2026-12-21）：
  - 仓库地址改为 `https://github.com/midongsang/hepu-os`（旧 `hepu-os/hepu-os` 不存在）；
  - 生效日期改为 2026-12-21（首提交为 2026-11-04，旧日期 2026-08-21 早于项目存在）；
  - 区分仓库中真实存在的组件与仓库外/闭源内容，并标注 `services/privacy-vault/`
    （114 行）、`services/graphics-server/`（120 行）目前是原型、不是完整实现；
  - 保留 `kernel/hal/`、`hug-sdk/` 等真实路径及行数说明；
  - 漏洞流程对齐 `SECURITY.md`，删除未证实的邮箱、PGP、赏金计划与远程执法描述。
- 清理代码中与新许可证冲突的旧文案：
  - `kernel/boot/boot.S`：版权指纹 `license` 改为 `GPLv3`、仓库 URL 改正，并按
    `hepu_fingerprint_t` 补齐 name/license/source 字段定长零填充（原来 `.asciz` 直接
    拼接导致结构体字段偏移错误）；`nm -S` 确认 `hepu_fingerprint` 大小为 0xe4（228B），
    与 C 结构体一致；
  - `kernel/sched/shell_help.c`、`user/apps/sysinfo/sysinfo.c`、`user/apps/diag/diag.c`、
    `kernel/arch/x86/creator_mode.c` 去掉“附加条款/不可移除”表述。
- `CONTRIBUTING.md` 上游地址改为真实仓库；`docs/architecture/DESIGN.md` 中旧
  “GPLv3 + 附加商业约束”段落同步为 GPLv3 标准许可证 + 独立商标/合作规则。
- `tools/check_docs.py` 增加规则 5：校验开源政策中的仓库路径存在、仓库地址非旧地址、
  `LICENSE` 为 GPLv3 全文且不含 `HEPU OS ADDITIONAL TERMS`、根目录存在 `NOTICE` 与
  `TRADEMARK.md`。

## 验证

- `python3 tools/gen_docs_index.py`、`python3 tools/check_docs.py`：warns=0 errors=0。
- `make -j2` 32 位内核构建成功；32 位 KUnit 重新运行 **56 套件 / 629 通过 / 0 失败 /
  6 跳过 / ALL PASS**（日志 `/tmp/kunit32_p14.log`，未入库；本轮为文案与书签结构改动）。
- `make -C user -j2`：无待编译目标（修改的 `sysinfo/diag` 不在当前用户程序构建目标中，
  仅字符串字面量改动）。

## 限制

- 以上是工程/文档对齐，不构成外部法律意见；商业合作合同条款仍需当事人自行审定。
- 推送到 GitHub 后需确认 GitHub 许可证识别已从旧 LICENSE 更新为 GPL-3.0；本环境
  不会伪造在线检查结果。
- `docs/history/` 与归档中的旧“附加条款”表述作为历史快照保留，不按现行政策修改。