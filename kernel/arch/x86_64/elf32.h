/* M1-06: i386 (ELF32) 解析/加载原语。
 * 与 elf64.c 平行，只做内核侧「读头 → 校验 → 定基址 → 按偏置铺段 → 相对重定位」。
 * 这里刻意不复用 elf64 结构体：ELF32 的程序头/动态项布局不同，混用必然读错。 */
#ifndef HEPU_ELF32_H
#define HEPU_ELF32_H

#include <stdint.h>

#define ELF32_PT_LOAD    1
#define ELF32_PT_DYNAMIC 2
#define ELF32_PT_INTERP  3

typedef struct __attribute__((packed)) {
    uint8_t  e_ident[16];
    uint16_t e_type;
    uint16_t e_machine;
    uint32_t e_version;
    uint32_t e_entry;
    uint32_t e_phoff;
    uint32_t e_shoff;
    uint32_t e_flags;
    uint16_t e_ehsize;
    uint16_t e_phentsize;
    uint16_t e_phnum;
    uint16_t e_shentsize;
    uint16_t e_shnum;
    uint16_t e_shstrndx;
} elf32_ehdr_t;

typedef struct __attribute__((packed)) {
    uint32_t p_type;
    uint32_t p_offset;
    uint32_t p_vaddr;
    uint32_t p_paddr;
    uint32_t p_filesz;
    uint32_t p_memsz;
    uint32_t p_flags;
    uint32_t p_align;
} elf32_phdr_t;

typedef struct __attribute__((packed)) {
    int32_t  d_tag;
    uint32_t d_val;
} elf32_dyn_t;

typedef struct __attribute__((packed)) {
    uint32_t r_offset;
    uint32_t r_info;
} elf32_rel_t;

int      elf32_verify(void *elf_data);
uint64_t elf32_get_entry(void *elf_data);
int      elf32_get_type(void *elf_data);
int      elf32_has_interp(void *elf_data, uint64_t size);
const char *elf32_find_interp(void *elf_data, uint64_t size);
uint64_t elf32_image_size(void *elf_data, uint64_t size);
uint64_t elf32_link_base(void *elf_data, uint64_t size);
void    *elf32_load_biased(void *elf_data, uint64_t size, uint64_t map_base);

#endif
