# 初次上传资产（已替换）

查询时间: 2026-12-09
GitHub Release: v0.65.0（release id 474557667）

| 资产 | 大小 | GitHub digest | updated_at |
|---|---|---|---|
| hepu64_single.img | 268435456 | sha256:8c2a43d5dc46c4772b0b0325aa869b2e4d4731672b1dbdd6162ec0d2b2b407ce | 2026-12-09T01:32:16Z |
| hepu64_uefi.img | 310395904 | sha256:4e01bb0d0196b74125e10cc11f669b8d72485252687a115cccafcf09680fe872 | 2026-12-09T01:32:16Z |

初次上传的 Legacy 镜像在 `tools/gate64.sh` 的 `shell-up` 段失败：
`GATE64: FAIL: serial shell bypass not entered`。失败日志见
`initial-upload-failure.log`。两个资产已于 2026-12-09T02:13Z 替换为本地已通过门禁的构建。
