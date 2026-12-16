/* M1-06: i386 (Linux 32-bit ABI) 初始栈构建。
 *
 * 与 user_stack64.c 同一套思路，但布局是 32 位 SysV：
 *   [esp] argc(4) | argv[](4×argc+NULL) | envp NULL(4)
 *   | auxv (type,value 各 4 字节，AT_NULL 结尾) | 字符串区
 * ld-linux.so.2 靠 AT_PHDR/AT_PHENT/AT_PHNUM 找主程序程序头，
 * 靠 AT_BASE 找自己的加载基址，靠 AT_ENTRY 跳主程序 _start。
 */
#include <stdint.h>
#include <stddef.h>
#include "uproc.h"

#define AT_NULL   0
#define AT_PHDR   3
#define AT_PHENT  4
#define AT_PHNUM  5
#define AT_PAGESZ 6
#define AT_BASE   7
#define AT_FLAGS  8
#define AT_ENTRY  9
#define AT_UID    11
#define AT_EUID   12
#define AT_GID    13
#define AT_EGID   14
#define AT_HWCAP  16
#define AT_CLKTCK 17
#define AT_SECURE 23
#define AT_RANDOM 25
#define AT_EXECFN 31

#define HEPU32_STACK_PAGES 256
#define HEPU32_STACK_SIZE  (HEPU32_STACK_PAGES * 4096)
#define HEPU32_STACK_TOP   0x70000000ULL

extern void vga_puts(const char *s);
extern uint64_t vmm64_phys_to_virt(uint64_t phys);
extern void vga_put_hex(uint64_t v);

static uint8_t *u32_virt_to_ptr(uint64_t user_pml4, uint64_t vaddr)
{
    if (!user_pml4) return 0;
    uint64_t *l4 = (uint64_t *)vmm64_phys_to_virt(user_pml4);
    if (!(l4[(vaddr >> 39) & 0x1FF] & 1)) return 0;
    uint64_t *l3 = (uint64_t *)vmm64_phys_to_virt(l4[(vaddr >> 39) & 0x1FF] & 0x000FFFFFFFFFF000ULL);
    if (!(l3[(vaddr >> 30) & 0x1FF] & 1)) return 0;
    uint64_t *l2 = (uint64_t *)vmm64_phys_to_virt(l3[(vaddr >> 30) & 0x1FF] & 0x000FFFFFFFFFF000ULL);
    if (!(l2[(vaddr >> 21) & 0x1FF] & 1)) return 0;
    uint64_t *l1 = (uint64_t *)vmm64_phys_to_virt(l2[(vaddr >> 21) & 0x1FF] & 0x000FFFFFFFFFF000ULL);
    if (!(l1[(vaddr >> 12) & 0x1FF] & 1)) return 0;
    uint64_t phys = l1[(vaddr >> 12) & 0x1FF] & 0x000FFFFFFFFFF000ULL;
    return (uint8_t *)vmm64_phys_to_virt(phys) + (vaddr & 0xFFF);
}

uint64_t hepu_build_initial_stack32(const uint64_t *stack_phys, const char *path,
                                    uint64_t entry_va, uint64_t phdr_va,
                                    uint32_t phnum, uint32_t phent,
                                    uint64_t user_pml4,
                                    uint64_t at_entry_va, uint64_t interp_base,
                                    int argc, const char *const argv[],
                                    int envc, const char *const envp[])
{
    if (!stack_phys || !stack_phys[0]) return 0;
    (void)entry_va;

    int nargc = argc;
    const char *const *nargv = argv;
    if (nargc < 1 || !nargv || !nargv[0]) { nargc = 1; nargv = 0; }
    if (nargc > HEPU_EXEC_MAX_ARGC) nargc = HEPU_EXEC_MAX_ARGC;
    const char *p0 = path ? path : "/bin/hello32";

    static uint8_t buf[4096];
    static uint8_t strbuf[2048];

    uint32_t argv_off[HEPU_EXEC_MAX_ARGC], argv_len[HEPU_EXEC_MAX_ARGC];
    uint32_t strings = 0;
    for (int a = 0; a < nargc; a++) {
        const char *s = nargv ? nargv[a] : 0;
        if (!s) s = p0;
        uint32_t l = 0; while (s[l]) l++;
        argv_len[a] = l; argv_off[a] = strings; strings += l + 1;
    }
    /* P0-4: 优先使用 execve 传入的 envp；若调用方没给（envp==NULL/0 条），
     * 保留旧兼容兜底 HOME/PATH/TERM，避免老 32 位 glibc 程序在 getenv 处崩。 */
    static const char *kenv[] = { "HOME=/", "PATH=/bin", "TERM=linux" };
    const char *elist[HEPU_EXEC_MAX_ENVC];
    int nenv = 0;
    if (envp && envc > 0) {
        nenv = envc;
        if (nenv > HEPU_EXEC_MAX_ENVC) nenv = HEPU_EXEC_MAX_ENVC;
        for (int e = 0; e < nenv; e++) elist[e] = envp[e] ? envp[e] : "";
    } else {
        nenv = 3;
        for (int e = 0; e < nenv; e++) elist[e] = kenv[e];
    }
    uint32_t env_off[HEPU_EXEC_MAX_ENVC], env_len[HEPU_EXEC_MAX_ENVC];
    for (int e = 0; e < nenv; e++) {
        uint32_t l = 0; while (elist[e][l]) l++;
        env_len[e] = l; env_off[e] = strings; strings += l + 1;
    }
    const char *plat = "i686";
    uint32_t plat_off = strings; strings += 5;
    uint32_t rand_off = strings; strings += 16;
    uint32_t strings_len = (strings + 15) & ~15u;
    uint64_t str_base = HEPU32_STACK_TOP - strings_len;

    /* argc + argv[] + NULL + envp[] + NULL + auxv 17 项 */
    uint64_t vec_len = 4ULL * (1 + (uint64_t)nargc + 1 + (uint64_t)nenv + 1) + 17 * 8;
    vec_len = (vec_len + 15) & ~15ULL;
    uint64_t rsp = str_base - vec_len - 64;
    rsp &= ~15ULL;

    uint32_t *v = (uint32_t *)buf;
    uint32_t vi = 0;
    v[vi++] = (uint32_t)nargc;
    for (int a = 0; a < nargc; a++) v[vi++] = (uint32_t)(str_base + argv_off[a]);
    v[vi++] = 0;                       /* argv NULL */
    for (int e = 0; e < nenv; e++) v[vi++] = (uint32_t)(str_base + env_off[e]);
    v[vi++] = 0;                       /* envp NULL 结尾 */
    v[vi++] = AT_PHDR;   v[vi++] = (uint32_t)phdr_va;
    v[vi++] = AT_PHENT;  v[vi++] = phent;
    v[vi++] = AT_PHNUM;  v[vi++] = phnum;
    v[vi++] = AT_PAGESZ; v[vi++] = 4096;
    v[vi++] = AT_BASE;   v[vi++] = (uint32_t)interp_base;
    v[vi++] = AT_FLAGS;  v[vi++] = 0;
    v[vi++] = AT_ENTRY;  v[vi++] = (uint32_t)at_entry_va;
    v[vi++] = AT_UID;    v[vi++] = 0;
    v[vi++] = AT_EUID;   v[vi++] = 0;
    v[vi++] = AT_GID;    v[vi++] = 0;
    v[vi++] = AT_EGID;   v[vi++] = 0;
    v[vi++] = AT_HWCAP;  v[vi++] = 0;
    v[vi++] = AT_CLKTCK; v[vi++] = 100;
    v[vi++] = AT_SECURE; v[vi++] = 0;
    v[vi++] = AT_RANDOM; v[vi++] = (uint32_t)(str_base + rand_off);
    v[vi++] = AT_EXECFN; v[vi++] = (uint32_t)(str_base + argv_off[0]);
    v[vi++] = AT_NULL;   v[vi++] = 0;
    uint32_t vec_used = vi * 4;
    if (vec_used > sizeof(buf)) { vga_puts("[STACK32] vectors too large\n"); return 0; }

    uint32_t off = 0;
    for (int a = 0; a < nargc; a++) {
        const char *s = nargv ? nargv[a] : 0;
        if (!s) s = p0;
        for (uint32_t i = 0; i <= argv_len[a]; i++)
            strbuf[off++] = (uint8_t)(i < argv_len[a] ? s[i] : 0);
    }
    for (int e = 0; e < nenv; e++)
        for (uint32_t i = 0; i <= env_len[e]; i++)
            strbuf[off++] = (uint8_t)(i < env_len[e] ? elist[e][i] : 0);
    for (uint32_t i = 0; i < 5; i++) strbuf[off++] = (uint8_t)plat[i];
    {
        extern uint64_t g_kernel_tick64;
        uint64_t seed = g_kernel_tick64 * 0x9E3779B97F4A7C15ULL + 0x1234567;
        for (uint32_t i = 0; i < 16; i++) {
            seed = seed * 6364136223846793005ULL + 1442695040888963407ULL;
            strbuf[off++] = (uint8_t)(seed >> 33);
        }
    }

    uint64_t region_lo = HEPU32_STACK_TOP - HEPU32_STACK_SIZE;
    if (rsp < region_lo || HEPU32_STACK_TOP < str_base + strings_len) {
        vga_puts("[STACK32] initial stack out of region\n");
        return 0;
    }
    if (strings_len > sizeof(strbuf)) { vga_puts("[STACK32] strings too long\n"); return 0; }

    uint64_t vaddr = rsp, left = vec_used, src = 0;
    while (left) {
        uint32_t chunk = 4096 - (uint32_t)(vaddr & 0xFFF);
        if (chunk > left) chunk = (uint32_t)left;
        uint8_t *dst = u32_virt_to_ptr(user_pml4, vaddr);
        if (!dst) { vga_puts("[STACK32] stack page not mapped\n"); return 0; }
        for (uint32_t i = 0; i < chunk; i++) dst[i] = buf[src + i];
        src += chunk; vaddr += chunk; left -= chunk;
    }
    vaddr = str_base; left = off; src = 0;
    while (left) {
        uint32_t chunk = 4096 - (uint32_t)(vaddr & 0xFFF);
        if (chunk > left) chunk = (uint32_t)left;
        uint8_t *dst = u32_virt_to_ptr(user_pml4, vaddr);
        if (!dst) { vga_puts("[STACK32] stack page not mapped\n"); return 0; }
        for (uint32_t i = 0; i < chunk; i++) dst[i] = strbuf[src + i];
        src += chunk; vaddr += chunk; left -= chunk;
    }

    vga_puts("[STACK32] rsp=");
    vga_put_hex(rsp);
    vga_puts(" argc=");
    vga_put_hex((uint64_t)nargc);
    vga_puts(" phdr=");
    vga_put_hex(phdr_va);
    vga_puts(" base=");
    vga_put_hex(interp_base);
    vga_puts("\n");
    return rsp;
}
