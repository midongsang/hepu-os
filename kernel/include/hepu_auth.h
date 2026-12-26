/* 赫普OS S3b：64 位 ring3 桌面锁屏/登录/首启账户 ABI（唯一事实源）。 */
#ifndef HEPU_AUTH_H
#define HEPU_AUTH_H

#include <stdint.h>

#define HEPU_AUTH_ABI 2u
#define HEPU_AUTH_CMD_STATUS 0u   /* 只读：configured/user/role */
#define HEPU_AUTH_CMD_VERIFY 1u   /* a2=pass 字符串；仅 /bin/udesk64.elf */
#define HEPU_AUTH_CMD_CREATE 2u   /* a2=hepu_auth_create_t*；仅 /bin/udesk64.elf */

#define HEPU_AUTH_ROLE_NONE      0
#define HEPU_AUTH_ROLE_NORMAL    1
#define HEPU_AUTH_ROLE_DEVELOPER 2

#define HEPU_AUTH_LANG_ZH 1u     /* 与 oobe64.c 一致：1=中文 2=English */
#define HEPU_AUTH_LANG_EN 2u

typedef struct {
    uint32_t abi;
    uint32_t configured;
    uint32_t role;
    char user[32];
} hepu_auth_status_t;

typedef struct {
    uint32_t abi;
    uint32_t role;
    char name[32];
    char pass[64];
    char admin_pass[64];
    uint32_t lang;           /* HEPU_AUTH_LANG_ZH / HEPU_AUTH_LANG_EN */
    int32_t utc_offset_min;  /* 例如北京 480 */
} hepu_auth_create_t;

#endif
