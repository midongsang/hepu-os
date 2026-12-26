/* 赫普OS S3b：64 位 ring3 桌面锁屏/登录/首启账户 ABI（唯一事实源）。 */
#ifndef HEPU_AUTH_H
#define HEPU_AUTH_H

#include <stdint.h>

#define HEPU_AUTH_ABI 4u
#define HEPU_AUTH_CMD_STATUS 0u   /* 只读：configured/user/role（session 生效） */
#define HEPU_AUTH_CMD_VERIFY 1u   /* a2=owner pass 字符串；仅 /bin/udesk64.elf（兼容保留） */
#define HEPU_AUTH_CMD_CREATE 2u   /* a2=hepu_auth_create_t*；仅 /bin/udesk64.elf */
#define HEPU_AUTH_CMD_LIST 3u     /* a2=hepu_auth_list_t*；任意 ring3 只读 */
#define HEPU_AUTH_CMD_LOGIN 4u    /* a2=hepu_auth_login_t*；仅 /bin/udesk64.elf */
#define HEPU_AUTH_CMD_CHANGE_PW 5u /* a2=hepu_auth_changepw_t*；udesk64/settings_gui */
#define HEPU_AUTH_CMD_SET_LANG 6u  /* a2=hepu_auth_setlang_t*；udesk64/settings_gui；S3b-4 */

#define HEPU_AUTH_ROLE_NONE      0
#define HEPU_AUTH_ROLE_NORMAL    1
#define HEPU_AUTH_ROLE_DEVELOPER 2

#define HEPU_AUTH_LANG_ZH 1u     /* 与 oobe64.c 一致：1=中文 2=English */
#define HEPU_AUTH_LANG_EN 2u

#define HEPU_AUTH_MAX_ACCOUNTS 9u /* 1 owner + 最多 8 个 /users.conf 本地账户 */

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

typedef struct {
    char name[32];
    uint32_t role;           /* HEPU_AUTH_ROLE_NORMAL / DEVELOPER */
    uint32_t owner;          /* 1=/account.conf 机主，0=/users.conf 附加账户 */
} hepu_auth_account_t;

typedef struct {
    uint32_t abi;
    uint32_t count;
    hepu_auth_account_t accounts[HEPU_AUTH_MAX_ACCOUNTS];
} hepu_auth_list_t;

typedef struct {
    uint32_t abi;
    char name[32];
    char pass[64];
} hepu_auth_login_t;

typedef struct {
    uint32_t abi;
    char old_pass[64];
    char new_pass[64];
} hepu_auth_changepw_t;

/* S3b-4: 修改系统界面语言；内核原子同步 /lang.conf 与 /system.conf。 */
typedef struct {
    uint32_t abi;
    uint32_t lang;           /* HEPU_AUTH_LANG_ZH / HEPU_AUTH_LANG_EN */
} hepu_auth_setlang_t;

#endif
