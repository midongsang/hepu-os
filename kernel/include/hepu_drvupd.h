/* 赫普OS P3：64 位 ring3 受控驱动仓库索引拉取 ABI（唯一事实源）。
 * 仅 /bin/drvupd.elf 可调用 SYS_DRIVER_REPO_FETCH(270)；内核固定请求
 * 宿主测试仓库 http://10.0.2.2:8081/drivers/index.txt（不接受用户 URL/Host），
 * 成功时把 HTTP 响应正文复制回用户缓冲。失败不伪造数据，由 worker 写失败状态供桌面提示。
 */
#ifndef HEPU_DRVUPD_H
#define HEPU_DRVUPD_H

#include <stdint.h>

#define HEPU_DRVUPD_ABI 1u
#define HEPU_DRVUPD_BODY_MAX 8192u
#define HEPU_DRVUPD_REPO_MAX_ENTRIES 32u
#define HEPU_DRVUPD_URL "http://10.0.2.2:8081/drivers/index.txt"

#endif /* HEPU_DRVUPD_H */