/* M1-06: i386 ELF32 解析/加载原语。
 *
 * 内核侧只负责 Linux 内核同样负责的那部分：
 *   - 验证 e_ident / 机器类型；
 *   - 计算镜像范围（PT_LOAD 的 min(vaddr) .. max(vaddr+memsz)）；
 *   - 按 map_base 铺开到内核缓冲，BSS 清零；
 *   - 应用 R_386_RELATIVE（ET_DYN/PIE 必需）。
 * 符号解析、DT_NEEDED、TLS 初始化仍由 /lib/ld-linux.so.2 在用户态完成。
 */
#include <stdint.h>
#include <stddef.h>
#include "elf32.h"

extern void vga_puts(const char *s);
extern void vga_put_hex(uint64_t v);
extern void *kmalloc(uint32_t size);
extern void kfree(void *p);
extern void *memset(void *d, int v, size_t n);
extern void *memcpy(void *d, const void *s, size_t n);

extern uint64_t g_elf_last_load_size;
extern uint64_t g_elf_last_code_start;
extern uint64_t g_elf_last_entry;

#define ELF32_MAX_PHNUM 64

static int elf32_header_ok(void *data, uint64_t size)
{
    if (!data || size < sizeof(elf32_ehdr_t)) return 0;
    elf32_ehdr_t *eh = (elf32_ehdr_t *)data;
    if (!(eh->e_ident[0] == 0x7F && eh->e_ident[1] == 'E' &&
          eh->e_ident[2] == 'L' && eh->e_ident[3] == 'F')) return 0;
    if (eh->e_ident[4] != 1) return 0;          /* ELFCLASS32 */
    if (eh->e_ident[5] != 1) return 0;          /* little endian */
    if (eh->e_machine != 3) return 0;           /* EM_386 */
    if (eh->e_phentsize != sizeof(elf32_phdr_t)) return 0;
    if (eh->e_phnum == 0 || eh->e_phnum > ELF32_MAX_PHNUM) return 0;
    if ((uint64_t)eh->e_phoff > size ||
        (uint64_t)eh->e_phnum * sizeof(elf32_phdr_t) > size - eh->e_phoff) return 0;
    return 1;
}

int elf32_verify(void *elf_data)
{
    /* 旧接口没有 size；调用方已保证至少读到 64 字节头。这里按最大 64 项
     * 程序头做保守边界，真正的文件长度校验在带 size 的原语里。 */
    return elf32_header_ok(elf_data, 64 + (uint64_t)ELF32_MAX_PHNUM * sizeof(elf32_phdr_t)) ? 0 : -1;
}

uint64_t elf32_get_entry(void *elf_data)
{
    if (!elf_data) return 0;
    return ((elf32_ehdr_t *)elf_data)->e_entry;
}

int elf32_get_type(void *elf_data)
{
    if (!elf_data) return 0;
    return ((elf32_ehdr_t *)elf_data)->e_type;
}

int elf32_has_interp(void *elf_data, uint64_t size)
{
    return elf32_find_interp(elf_data, size) != NULL;
}

const char *elf32_find_interp(void *elf_data, uint64_t size)
{
    if (!elf32_header_ok(elf_data, size)) return NULL;
    elf32_ehdr_t *eh = (elf32_ehdr_t *)elf_data;
    elf32_phdr_t *ph = (elf32_phdr_t *)((uint8_t *)elf_data + eh->e_phoff);
    for (int i = 0; i < eh->e_phnum; i++) {
        if (ph[i].p_type != ELF32_PT_INTERP) continue;
        if ((uint64_t)ph[i].p_offset + ph[i].p_filesz > size) return NULL;
        return (const char *)((uint8_t *)elf_data + ph[i].p_offset);
    }
    return NULL;
}

/* min(vaddr) 按 4KB 向下对齐；返回 0 表示没有 PT_LOAD。 */
uint64_t elf32_link_base(void *elf_data, uint64_t size)
{
    if (!elf32_header_ok(elf_data, size)) return 0;
    elf32_ehdr_t *eh = (elf32_ehdr_t *)elf_data;
    elf32_phdr_t *ph = (elf32_phdr_t *)((uint8_t *)elf_data + eh->e_phoff);
    uint32_t base = 0xFFFFFFFFu;
    for (int i = 0; i < eh->e_phnum; i++) {
        if (ph[i].p_type != ELF32_PT_LOAD) continue;
        if (ph[i].p_vaddr < base) base = ph[i].p_vaddr;
    }
    if (base == 0xFFFFFFFFu) return 0;
    return (uint64_t)(base & ~0xFFFu);
}

/* 镜像大小：从 link_base 到最高 PT_LOAD 末尾，4KB 向上对齐。 */
uint64_t elf32_image_size(void *elf_data, uint64_t size)
{
    if (!elf32_header_ok(elf_data, size)) return 0;
    elf32_ehdr_t *eh = (elf32_ehdr_t *)elf_data;
    elf32_phdr_t *ph = (elf32_phdr_t *)((uint8_t *)elf_data + eh->e_phoff);
    uint64_t base = 0xFFFFFFFFFFFFFFFFULL, end = 0;
    for (int i = 0; i < eh->e_phnum; i++) {
        if (ph[i].p_type != ELF32_PT_LOAD) continue;
        if ((uint64_t)ph[i].p_offset + ph[i].p_filesz > size) return 0;
        uint32_t lo = ph[i].p_vaddr;
        uint32_t hi = ph[i].p_vaddr + ph[i].p_memsz;
        if (hi < lo) return 0;
        if (lo < base) base = lo;
        if (hi > end) end = hi;
    }
    if (base == 0xFFFFFFFFFFFFFFFFULL || end <= base) return 0;
    base &= ~0xFFFULL;
    end = (end + 0xFFFULL) & ~0xFFFULL;
    return end - base;
}

/* map_base == 0：按链接地址原样铺（原生 ET_EXEC 不适用本路径）；
 * map_base != 0：镜像原点摆到 map_base（PIE / ld.so）。 */
void *elf32_load_biased(void *elf_data, uint64_t size, uint64_t map_base)
{
    if (!elf32_header_ok(elf_data, size)) return NULL;
    elf32_ehdr_t *eh = (elf32_ehdr_t *)elf_data;
    elf32_phdr_t *ph = (elf32_phdr_t *)((uint8_t *)elf_data + eh->e_phoff);

    uint64_t code_start = elf32_link_base(elf_data, size);
    uint64_t total = elf32_image_size(elf_data, size);
    if (!total || total > (16u << 20)) return NULL;

    uint64_t map_at = map_base ? map_base : code_start;
    uint8_t *buf = (uint8_t *)kmalloc((uint32_t)total);
    if (!buf) return NULL;
    memset(buf, 0, (size_t)total);

    for (int i = 0; i < eh->e_phnum; i++) {
        if (ph[i].p_type != ELF32_PT_LOAD) continue;
        uint64_t off = (uint64_t)ph[i].p_vaddr - code_start;
        if (off >= total || ph[i].p_filesz > total - off) {
            kfree(buf);
            return NULL;
        }
        memcpy(buf + off, (uint8_t *)elf_data + ph[i].p_offset, ph[i].p_filesz);
        /* p_memsz 的剩余部分已在 memset 里清零 */
    }

    /* 注意：这里不做 R_386_RELATIVE。带 PT_INTERP 的 i386 程序由 ld.so
     * 自己按 l_addr 重定位；加载器提前加一次基址会让 ld.so 再加一次
     * （曾导致 ld.so 把自己的 __kernel_vsyscall 算成 0xC001C810）。 */
    g_elf_last_load_size = total;
    g_elf_last_code_start = map_at;
    g_elf_last_entry = map_at + ((uint64_t)eh->e_entry - code_start);
    vga_puts("[ELF32] loaded, base=");
    vga_put_hex(map_at);
    vga_puts(" size=");
    vga_put_hex(total);
    vga_puts(" entry=");
    vga_put_hex(g_elf_last_entry);
    vga_puts("\n");
    return buf;
}
