/* ============================================================================
 * 赫普OS 64位 - 用户态链接脚本
 * 用户态地址空间：代码段从0x400000开始
 * ========================================================================== */

ENTRY(_start)

/* H3 W^X：原生用户程序也必须拆成独立的只执行/只读/可写 PT_LOAD 段。
 * 旧脚本把 .text/.rodata/.data/.bss 连续排在同一页，ld 只能生成一个 RWE
 * LOAD；内核即使按 p_flags 映射，也无法把 .data 变成 NX 而同时保住 .text。
 * 段间按页对齐后，ld 按 p_flags 自动生成 R E / R / RW 三个独立 LOAD
 * （不用 PHDRS：无内容的段会生成 vaddr=0 的空 LOAD，污染 elf64_link_base）。 */
SECTIONS
{
    . = 0x40000000;

    .text : {
        *(.text)
        *(.text.*)
        *(.init)
        *(.fini)
    }

    . = ALIGN(0x1000);

    .rodata : {
        *(.rodata)
        *(.rodata.*)
    }

    . = ALIGN(0x1000);

    .data : {
        *(.data)
        *(.data.*)
    }

    .bss : {
        *(.bss)
        *(.bss.*)
        *(COMMON)
    }

    /DISCARD/ : {
        *(.comment)
        /* V0.33: 只丢 .note.GNU-stack，不要用 *(.note*) ——
         * 那会把 .note.ABI-tag 一起丢掉，
         * 导致内核的 elf64_is_linux_abi() 判不出 GNU/Linux ABI 标记，
         * 把用 Linux 号表的程序误判成 Hepu 原生程序。 */
        *(.note.GNU-stack)
        *(.note.stapsdt)
        *(.eh_frame)
    }
}
