/* ============================================================================
 * 赫普OS 64位 - ELF加载器
 * 从32位dynld.c移植，修改为64位ELF结构
 * V0.10.75: 初始版本，支持ELF64验证、加载、符号解析、重定位
 * ========================================================================== */

#ifndef ELF64_H
#define ELF64_H

#include <stdint.h>

/* ELF魔数 */
#define ELF_MAGIC 0x464C457F  /* "\x7FELF" */

/* ELF类 */
#define ELFCLASS32 1
#define ELFCLASS64 2

/* 数据编码 */
#define ELFDATA2LSB 1

/* 机器类型 */
#define EM_386    3
#define EM_X86_64 62

/* ELF类型 */
#define ET_EXEC 2
#define ET_DYN  3

/* 进程 ABI 类型（V0.33）
 * 原生 ABI 优先，Linux 兼容只是附加层（见 PHILOSOPHY.md 第四节）。
 * env_type 按**进程**判定，不是全局开关 —— 全局开关会让原生程序被兼容层
 * 的号表翻译，原生 read(2) 会被当成 Linux open(2)。 */
#define ENV_NATIVE       0   /* Hepu 原生 ABI */
#define ENV_LINUX_COMPAT 1   /* Linux/GNU ABI 兼容层（ELF64） */
#define ENV_LINUX32      2   /* Linux i386 ABI 兼容层（ELF32 + int 0x80） */

/* ELF64头 */
typedef struct {
    uint32_t e_magic;        /* 0x7F 'E' 'L' 'F' */
    uint8_t  e_class;        /* 1=32位, 2=64位 */
    uint8_t  e_data;         /* 1=小端 */
    uint8_t  e_ident_version; /* 1 */
    uint8_t  e_osabi;        /* OS ABI */
    uint8_t  e_abiversion;   /* ABI版本 */
    uint8_t  e_pad[7];       /* 填充 */
    uint16_t e_type;         /* 2=EXEC, 3=DYN */
    uint16_t e_machine;      /* 62=AMD64 */
    uint32_t e_version;      /* 1 */
    uint64_t e_entry;        /* 入口点地址 */
    uint64_t e_phoff;        /* 程序头偏移 */
    uint64_t e_shoff;        /* 节头偏移 */
    uint32_t e_flags;        /* 标志 */
    uint16_t e_ehsize;       /* ELF头大小 */
    uint16_t e_phentsize;    /* 程序头条目大小 */
    uint16_t e_phnum;        /* 程序头数量 */
    uint16_t e_shentsize;    /* 节头条目大小 */
    uint16_t e_shnum;        /* 节头数量 */
    uint16_t e_shstrndx;     /* 节名字符串表索引 */
} __attribute__((packed)) elf64_header_t;

/* ELF64程序头 */
typedef struct {
    uint32_t p_type;         /* 段类型 */
    uint32_t p_flags;        /* 段标志 */
    uint64_t p_offset;       /* 文件偏移 */
    uint64_t p_vaddr;        /* 虚拟地址 */
    uint64_t p_paddr;        /* 物理地址 */
    uint64_t p_filesz;       /* 文件中大小 */
    uint64_t p_memsz;        /* 内存中大小 */
    uint64_t p_align;        /* 对齐 */
} __attribute__((packed)) elf64_phdr_t;

/* 程序头类型 */
#define PT_NULL    0
#define PT_LOAD    1
#define PT_DYNAMIC 2
#define PT_INTERP  3
#define PT_NOTE    4
#define PT_SHLIB   5
#define PT_PHDR    6

/* 程序头标志 */
#define PF_X 1
#define PF_W 2
#define PF_R 4

/* ELF64节头 */
typedef struct {
    uint32_t sh_name;        /* 节名索引 */
    uint32_t sh_type;        /* 节类型 */
    uint64_t sh_flags;       /* 节标志 */
    uint64_t sh_addr;        /* 虚拟地址 */
    uint64_t sh_offset;      /* 文件偏移 */
    uint64_t sh_size;        /* 节大小 */
    uint32_t sh_link;        /* 链接索引 */
    uint32_t sh_info;        /* 附加信息 */
    uint64_t sh_addralign;   /* 对齐 */
    uint64_t sh_entsize;     /* 条目大小 */
} __attribute__((packed)) elf64_shdr_t;

/* 节类型 */
#define SHT_NULL     0
#define SHT_PROGBITS 1
#define SHT_SYMTAB   2
#define SHT_STRTAB   3
#define SHT_RELA     4
#define SHT_HASH     5
#define SHT_DYNAMIC  6
#define SHT_NOTE     7
#define SHT_NOBITS   8
#define SHT_REL      9
#define SHT_DYNSYM   11

/* ELF64符号表项 */
typedef struct {
    uint32_t st_name;        /* 符号名索引 */
    uint8_t  st_info;        /* 类型和绑定 */
    uint8_t  st_other;       /* 可见性 */
    uint16_t st_shndx;       /* 节索引 */
    uint64_t st_value;       /* 符号值 */
    uint64_t st_size;        /* 符号大小 */
} __attribute__((packed)) elf64_sym_t;

/* ELF64重定位项（带附加数） */
typedef struct {
    uint64_t r_offset;       /* 重定位偏移 */
    uint64_t r_info;         /* 符号索引和类型 */
    int64_t  r_addend;       /* 附加数 */
} __attribute__((packed)) elf64_rela_t;

/* 重定位宏 */
#define ELF64_R_SYM(i)    ((i) >> 32)
#define ELF64_R_TYPE(i)   ((i) & 0xFFFFFFFF)

/* x86_64重定位类型 */
#define R_X86_64_NONE       0
#define R_X86_64_64         1
#define R_X86_64_PC32       2
#define R_X86_64_GOT32      3
#define R_X86_64_PLT32      4
#define R_X86_64_COPY       5
#define R_X86_64_GLOB_DAT   6
#define R_X86_64_JUMP_SLOT  7
#define R_X86_64_RELATIVE   8
#define R_X86_64_GOTPCREL   9
#define R_X86_64_32         10
#define R_X86_64_32S        11
#define R_X86_64_16         12
#define R_X86_64_PC16       13
#define R_X86_64_8          14
#define R_X86_64_PC8        15

/* ELF64动态段项 */
typedef struct {
    int64_t  d_tag;
    uint64_t d_un;
} __attribute__((packed)) elf64_dyn_t;

/* 动态标签 */
#define DT_NULL     0
#define DT_NEEDED   1
#define DT_PLTRELSZ 2
#define DT_PLTGOT   3
#define DT_HASH     4
#define DT_STRTAB   5
#define DT_SYMTAB   6
#define DT_RELA     7
#define DT_RELASZ   8
#define DT_RELAENT  9
#define DT_STRSZ    10
#define DT_SYMENT   11
#define DT_SONAME   14
#define DT_RPATH    15
#define DT_SYMBOLIC 16
#define DT_REL      17
#define DT_RELSZ    18
#define DT_RELENT   19
#define DT_PLTREL   20
#define DT_DEBUG    21
#define DT_JMPREL   23

/* 已加载的ELF模块 */
typedef struct {
    int used;
    char name[64];
    void *base;              /* 加载基地址 */
    uint64_t size;           /* 总大小 */
    elf64_header_t *ehdr;    /* ELF头 */
    elf64_sym_t *symtab;     /* 符号表 */
    char *strtab;            /* 字符串表 */
    uint64_t strtab_size;    /* 字符串表大小 */
} elf64_loaded_t;

#define ELF64_MAX_LOADED 8
#define ELF64_MAX_PHNUM  128

/* 函数声明 */
void elf64_init(void);
int elf64_verify(void *elf_data);
uint64_t elf64_get_entry(void *elf_data);
void *elf64_load(void *elf_data, uint64_t size);
/* 带加载偏置的加载（V0.33）
 * map_base == 0  → 与 elf64_load 等价（按链接地址原样映射）
 * map_base != 0  → 镜像按 map_base 摆放（ET_DYN/PIE 用），
 *                  入口点与 R_X86_64_RELATIVE 重定位按同一偏置修正。
 * 装载后：
 *   g_elf_last_code_start = 映射基址（镜像首字节对应的虚拟地址）
 *   g_elf_last_entry      = 修正后的入口点虚拟地址
 *   g_elf_last_load_size  = 镜像总大小
 */
void *elf64_load_biased(void *elf_data, uint64_t size, uint64_t map_base);
/* 镜像大小（加载前就能知道要占多大 VA；失败返回 0） */
uint64_t elf64_image_size(void *elf_data, uint64_t size);
/* P1-2: 简单原生 ET_EXEC（无 PT_INTERP/PT_DYNAMIC）直接映射预检。
 * 返回 1 = 已校验并填好 g_elf_last_*，调用方无需 elf64_load_biased，
 *         由 user_process.c 从原始 ELF 缓冲直接建页；
 * 返回 0 = 不适用或非法，调用方回退到 elf64_load_biased（错误口径不变）。 */
int elf64_prepare_direct(void *elf_data, uint64_t size);
extern uint64_t g_elf_last_code_start;   /* 映射基址 */
extern uint64_t g_elf_last_entry;        /* 修正后的入口点 */
extern uint64_t g_elf_last_load_size;    /* 镜像总大小 */

/* ABI 判定（V0.33）：判断一个 ELF 是 Hepu 原生还是 Linux/GNU 兼容对象。
 * 判定依据（任一命中即判为 Linux 兼容）：
 *   1) 有 PT_INTERP（动态链接器）—— 一定是 Linux 风格的可执行文件；
 *   2) 有 .note.ABI-tag（GNU/Linux ABI 标记）；
 *   3) 链接基址落在 Hepu 原生程序区之外；
 *   4) e_type == ET_DYN（PIE，需要加载偏置才能落进用户窗口）。
 * 全部不命中 → Hepu 原生 ABI。 */
int elf64_is_linux_abi(void *elf_data, uint64_t size);
/* 取 ELF 类型（ET_EXEC=2 / ET_DYN=3） */
uint16_t elf64_get_type(void *elf_data);
/* 取链接基址（最小 PT_LOAD 的 p_vaddr），失败返回 0 */
uint64_t elf64_link_base(void *elf_data, uint64_t size);

/* H3 W^X：计算 ELF 映像某一页的权限（与 mmap PROT_* 同编码：
 * bit0=R, bit1=W, bit2=X）。image_origin 是镜像原点（code_start，页对齐），
 * map_base 是原点对应的用户 VA；支持 ELF64 与 ELF32。
 * 返回 1=该页有 PT_LOAD 覆盖（*prot_out 为按 p_flags 合并后的权限）；0=无覆盖；
 * -1=ELF 头/程序头表非法。 */
#define ELF_PROT_READ  1u
#define ELF_PROT_WRITE 2u
#define ELF_PROT_EXEC  4u
int elf_image_page_prot(const void *elf, uint64_t size, uint64_t image_origin,
                        uint64_t map_base, uint64_t va, uint8_t *prot_out);
/* V0.33 SEC-15: 是否带 PT_INTERP（动态链接器）。
 * HepuOS 不实现动态链接器加载 ⇒ 带 PT_INTERP 的程序应在 exec 阶段被明确拒绝。
 * 判据必须来自 ELF 本身，**不能**用「文件名含 dyn」之类的启发式。 */
int elf64_has_interp(void *elf_data, uint64_t size);
int elf64_load_library(const char *name, void *data, uint64_t size);
void *elf64_lookup_symbol(const char *name);
int elf64_relocate(elf64_loaded_t *lib);
const char *elf64_find_interp(void *elf_data, uint64_t size);

#endif /* ELF64_H */
