/* ============================================================================
 * HepuBoot v1.02 - 赫普OS自研引导加载程序 (GAS / AT&T)
 * 由赫普OS内核工程自研，不依赖GRUB/SYSLINUX等外部引导器
 * 学习GRUB优点：Multiboot兼容、模块化设计、配置文件、三模式降级
 *
 * 双变体（通过 -DISOBoot 区分）：
 *   - ISO变体：El Torito No-Emulation 引导映像，INT13 AH=42 块=2048字节
 *   - HDD变体：MBR stage2，INT13 AH=42 块=512字节
 *
 * 统一基址 0x7C00（由链接脚本 hepboot.ld 固定）
 * 功能：读取内核到 0x100000 → 收集E820 → 构造Multiboot info
 *       → 开A20 → 进保护模式 → 跳转内核 (_start)
 * ========================================================================== */

/* ---------- 编译期配置（可由-D覆盖） ---------- */
#ifdef ISOBoot
#ifndef KERNEL_LBA
#define KERNEL_LBA      21          /* ISO布局：内核起始LBA(2048字节块) */
#endif
#ifndef KERNEL_SECTORS
#define KERNEL_SECTORS  214         /* 内核占用块数 */
#endif
#define SECTOR_SHIFT    11          /* 每块字节数: 2048 */
#else
#ifndef KERNEL_LBA
#define KERNEL_LBA      5           /* HDD布局：内核起始LBA(512字节块, stage2占LBA1-4) */
#endif
#ifndef KERNEL_SECTORS
#define KERNEL_SECTORS  848         /* 内核占用块数 */
#endif
#define SECTOR_SHIFT    9           /* 每块字节数: 512 */
#endif

#define KERNEL_LOAD_ADDR 0x00100000  /* 内核加载物理地址 */
#define DAP_BUFFER       0x00007B00  /* 磁盘地址包缓冲区 */
#define E820_BUFFER      0x00009000  /* E820临时缓冲(24字节条目) V4.59-E104 */
#define MMAP_BUFFER      0x00009400  /* Multiboot mmap 区 (原0x9200在E820范围内!) */
#define GDT_ADDR         0x00009800  /* GDT(264字节, 33描述符). V4.99扩大, 索引32@0x9900. 避开MBINFO(0x9700) */
#define GDTR_ADDR        0x00009908  /* GDTR 伪描述符(GDT之后) */
#define RM16_STUB_ADDR   0x00001000  /* 清PE+IRET低地址桩代码区 */
#define MBINFO_ADDR      0x00009700  /* Multiboot info 结构 */
#define STACK_ADDR       0x00008F00  /* 保护模式栈顶(向下增长) 原0x8800覆盖stage2! */

/* V6.50: VBE高分辨率支持 (缓冲区放在0x7000-0x77FF, 避开stage2@0x8000) */
#define VBE_CTRL_BUF     0x00007000
#define VBE_MODE_BUF     0x00007200
#define VBE_VARS         0x00007400
#define VBE_TARGET_MODE  0x0115      /* 目标VBE模式: 800x600x24bpp */
/* V6.52: 引导失败计数 - 存储在磁盘LBA 10，读取到0x7500 */
#define BOOT_STATE_LBA   10
#define BOOT_STATE_ADDR  0x00007E00  /* MBR之后、stage2之前的安全区域 */
#define BOOT_STATE_MAGIC 0x48455055  /* "HEPU" */
#define BOOT_FAIL_THRESHOLD 3        /* 连续失败3次自动进恢复模式 */

#define MB_BOOT_MAGIC    0x2BADB002  /* 引导器返回给内核的magic(Multiboot boot magic) */
#define MB_HEADER_MAGIC  0x1BADB002  /* 内核Multiboot头魔数(Multiboot header magic) */
                                     /* V2.02修复: 验证内核头必须用0x1BADB002.
                                        原误用MB_BOOT_MAGIC(0x2BADB002)比较[0x100000],
                                        内核头实为0x1BADB002→永远不匹配→永远走失败路径
                                        (1声+长停)→误导排错, 且无法验证A20/内核加载 */

/* ---------- 代码 ---------- */
    .code16
    .section .text
    .globl _start
_start:
    cli
    /* 初始化段寄存器 (DS=ES=SS=0) */
    xorw %ax, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %ss
    movw $0x7C00, %sp       /* V6.37: 栈移到0x7C00(BIOS/DOS常用栈区域, 避免BIOS切换栈) */
    movb %dl, boot_drive        /* 保存引导驱动器号 */
    /* V6.41: 初始化递归检测变量(0x4000自由内存初始值不确定, 必须清零):
       0x4000=ret_ip, 0x4002=saved_sp, 0x4004=in_int13 */
    xorw %ax, %ax
    movw %ax, %ds
    movw %ax, 0x4000
    movw %ax, 0x4002
    movb %al, 0x4004

#ifdef DEBUG_BOOT
    /* 诊断版: 强制设置80x25彩色文本模式(INT10 AH=0 AL=3)
       保证VGA文本模式, 使0xB8000直写必然有效 */
    movw $0x0003, %ax
    int $0x10
    /* 清屏 */
    movw $0xB800, %ax
    movw %ax, %es
    xorw %di, %di
    movw $2000, %cx
    movw $0x0720, %ax
    rep stosw
#endif
    movb $0, vga_row
    movb $0, vga_col

    /* 显示HepuBoot大标题（确保用户能看到引导器已启动） */
    pushw %es
    movw $0xB800, %ax
    movw %ax, %es
    /* 清空前3行 */
    xorw %di, %di
    movw $240, %cx
    movw $0x1F20, %ax  /* 蓝底白字 */
    rep stosw
    /* 第0行：HepuBoot */
    movw $0, %di
    movw $0x1F48, %ax  /* H */
    stosw
    movw $0x1F65, %ax  /* e */
    stosw
    movw $0x1F70, %ax  /* p */
    stosw
    movw $0x1F75, %ax  /* u */
    stosw
    movw $0x1F42, %ax  /* B */
    stosw
    movw $0x1F6F, %ax  /* o */
    stosw
    movw $0x1F6F, %ax  /* o */
    stosw
    movw $0x1F74, %ax  /* t */
    stosw
    popw %es
    movb $1, vga_row
    movb $0, vga_col

    /* 显示启动信息 (VGA直写) */
    movw $msg_boot, %si
    call print_str
    /* V6.52: 检测F8键，显示引导菜单（正常/安全/恢复模式） */
    call check_f8_and_menu
    /* V0.10.5: 检查启动失败计数 - 临时禁用(call指令地址偏移问题)
       函数定义保留在文件末尾，后续重构stage2后启用
    call check_boot_fail_count */
    /* 状态标记 G(加载GDT) */
    movw $msg_gdt, %si
    call print_str
    /* 状态标记 A(启用A20) */
    movw $msg_a20, %si
    call print_str
    /* 状态标记 R(开始读盘) */
    movw $msg_reading, %si
    call print_str
    /* V0.10.5: 显示内核LBA(高16位+低16位) */
    movw $msg_kernel_lba, %si
    call print_str
    movl $KERNEL_LBA, %eax
    movw %ax, %cx
    shrl $16, %eax
    call print_hex16
    movw %cx, %ax
    call print_hex16

    /* ---- 读取内核到 0x100000 ---- */
    call read_kernel
    testb %al, %al
    jne kernel_read_ok
    /* 内核读取失败: 显示明显错误信息并停止 */
    movw $0xB800, %ax
    movw %ax, %es
    movw $160*2, %di
    movw $0x4F20, %ax  /* 红底白字空格 */
    movw $80, %cx
    rep stosw
    movw $160*2+2*10, %di
    movw $0x4F4B, %ax  /* K */
    stosw
    movw $0x4F45, %ax  /* E */
    stosw
    movw $0x4F52, %ax  /* R */
    stosw
    movw $0x4F4E, %ax  /* N */
    stosw
    movw $0x4F45, %ax  /* E */
    stosw
    movw $0x4F4C, %ax  /* L */
    stosw
    movw $0x4F20, %ax  /* space */
    stosw
    movw $0x4F52, %ax  /* R */
    stosw
    movw $0x4F45, %ax  /* E */
    stosw
    movw $0x4F41, %ax  /* A */
    stosw
    movw $0x4F44, %ax  /* D */
    stosw
    movw $0x4F20, %ax  /* space */
    stosw
    movw $0x4F45, %ax  /* E */
    stosw
    movw $0x4F52, %ax  /* R */
    stosw
    movw $0x4F52, %ax  /* R */
    stosw
    movw $0x4F4F, %ax  /* O */
    stosw
    movw $0x4F52, %ax  /* R */
    stosw
    xorw %ax, %ax
    movw %ax, %es
    /* 显示按任意键重启 */
    movb $4, vga_row
    movb $0, vga_col
    movw $msg_press_reset, %si
    call print_str
    /* 开中断+轮询键盘 */
    sti
kernel_read_fail_loop:
    movb $0x01, %ah
    int $0x16
    jz kernel_read_fail_loop
    movb $0x00, %ah
    int $0x16
    movb $0xFE, %al
    outb %al, $0x64
kernel_read_fail_halt:
    hlt
    jmp kernel_read_fail_halt
kernel_read_ok:
    /* 诊断: read_kernel成功返回, 写"R1"到行6 */
    pushw %es
    movw $0xB800, %ax
    movw %ax, %es
    movw $0x600, %di
    movw $('R' | 0x0F00), %es:(%di)
    movw $('1' | 0x0F00), %es:2(%di)
    popw %es
    /* V5.13: 跳过print_str(可能vga_row异常导致越界写), 直接进collect_e820 */
#ifdef DEBUG_BOOT
    /* 诊断模式: 打印内核块数并延时(V4.94c: print_hex8已修复) */
    movw $msg_blocks, %si
    call print_str
    movl $KERNEL_SECTORS, %eax
    call print_dec32
    movw $msg_crlf, %si
    call print_str
    call delay
#endif
    /* ---- V2.09 重入入口修复(关键!) ----
       根因: MBR读stage2到0x7C00覆盖自身, INT13返回后CPU从stage2中部
       (0x7C5A, 即打印换行处)进入, 跳过了开头的call read_kernel(0x7C36)
       → 内核从未加载到0x100000 → 进保护模式跳转空内存 → 执行垃圾
       → 三重故障 → 黑屏回BIOS. 这正是真机"GD OK后黑屏"且无K0日志的根因.
       修复: 在collect_e820前检测0x20000内核头魔数, 未加载则补调read_kernel.
       正常从0x7C00进入时read_kernel已执行, 魔数存在→跳过, 不重复读盘.
       从0x7C5A进入时魔数不存在→补读, 保证跳转内核前0x100000有真实内核. */
    /* V5.12: 跳过魔数检测(第一次读盘已确认成功) */
    /* V5.12诊断: 标记'E'=执行到collect_e820前 */
    movw $0xB800, %ax
    movw %ax, %es
    movw $('E' | 0x0F00), %es:160*0+2*12
    xorw %ax, %ax
    movw %ax, %es
    /* V6.52: 检查引导失败计数 - 临时禁用(stage2代码布局敏感，call指令导致地址偏移)
       函数定义保留在文件末尾，后续重构stage2后启用 */
    /* call check_boot_fail_count */
    /* ---- 收集E820内存映射 ---- */
    call collect_e820
    /* V0.10.5: ACPI RSDP查找 - 临时禁用调试
    call find_acpi_rsdp
    movl %eax, acpi_rsdp_addr
    */
    /* V0.10.5: VBE图形模式设置 - 临时禁用调试
       问题: VBE设置后切换到图形模式，但后续print_str仍写入0xB8000文本显存，
       导致在图形模式下看不到输出。需要先实现图形模式下的文本输出，
       或者在内核启动后再设置VBE模式。
    cmpb $0, boot_mode
    jne skip_vbe
    call detect_vbe
    jc skip_vbe
    call set_vbe_mode
skip_vbe: */
#ifdef DEBUG_BOOT
    /* V2.06: E820 map_count显示移除, 腾空间给保护模式VGA标记(行8 K!).
       内存检测结果由内核multiboot_init消费, 此处不再显示 */
#endif
    /* ---- 构造Multiboot info ---- */
    call build_mbinfo

    /* ---- 开A20线: 组合方法(BIOS最可靠 + Fast A20兜底) ----
       V2.01修复: 原仅用port 0x92(Fast A20), 现代笔记本芯片组常失效;
       A20关闭时CPU访问1MB以上(内核0x101000)会回绕到0x00000执行垃圾→崩.
       先试BIOS INT15 AX=0x2401(返回CF=0即成功), 再无条件Fast A20双保险 */
    movw $0x2401, %ax
    int $0x15
    inb $0x92, %al
    orb $0x02, %al
    outb %al, $0x92

#ifdef DEBUG_BOOT
    /* 诊断模式: 打印跳转信息 */
    movw $msg_jump, %si
    call print_str
    /* 关键: 跳内核前等待按键, 避免诊断信息一闪而过
       用户看完按任意键(INT16 AH=0阻塞)才继续引导 */
    movw $msg_presskey, %si
    call print_str
    /* V2.12: 去掉INT16阻塞等待(QEMU无键盘输入→SeaBIOS等待卡死).
       改延时自动继续, 诊断信息仍可读; 真机同样自动. */
    call delay
    call delay
#endif
    /* 状态标记 P(进保护模式) */
    movw $msg_prot, %si
    call print_str
    /* 诊断: 即将调用enter_protected, 写"GO"到行6 */
    pushw %es
    movw $0xB800, %ax
    movw %ax, %es
    movw $0x600, %di
    movw $('G' | 0x0F00), %es:(%di)
    movw $('O' | 0x0F00), %es:2(%di)
    popw %es
    /* V6.52: 检查引导失败计数 - 移到enter_protected前测试，仍因BUG-19无法启动
       根因: stage2非位置无关代码，添加call导致所有标签地址偏移3字节，
       底层操作(递归检测/INT13包装/实模式切换)对地址布局有隐含依赖
       解决方案: 重构stage2为核心段+扩展段，扩展段固定地址 */
    /* call check_boot_fail_count */
    /* ---- 进入保护模式并跳转内核 ---- */
    call enter_protected
    /* 如果enter_protected返回，说明失败 */
    movw $0xB800, %ax
    movw %ax, %es
    movw $160*4, %di
    movw $0x4F20, %ax
    movw $80, %cx
    rep stosw
    movw $160*4+2*8, %di
    movw $0x4F42, %ax  /* B */
    stosw
    movw $0x4F4F, %ax  /* O */
    stosw
    movw $0x4F4F, %ax  /* O */
    stosw
    movw $0x4F54, %ax  /* T */
    stosw
    movw $0x4F20, %ax  /* space */
    stosw
    movw $0x4F46, %ax  /* F */
    stosw
    movw $0x4F41, %ax  /* A */
    stosw
    movw $0x4F49, %ax  /* I */
    stosw
    movw $0x4F4C, %ax  /* L */
    stosw
    /* 显示错误代码 */
    movw $160*5, %di
    movw $0x4F20, %ax
    movw $80, %cx
    rep stosw
    movw $160*5+2*8, %di
    movw $0x4F45, %ax  /* E */
    stosw
    movw $0x4F52, %ax  /* R */
    stosw
    movw $0x4F52, %ax  /* R */
    stosw
    movw $0x4F3A, %ax  /* : */
    stosw
    movb %al, %bl  /* 错误代码 */
    call print_error_code_vga
    xorw %ax, %ax
    movw %ax, %es
    /* 强制暂停 */
    cli
1:
    hlt
    jmp 1b

/* 打印错误代码到VGA (BL=错误代码) */
print_error_code_vga:
    pushw %ax
    pushw %cx
    movb %bl, %al
    movb $0x0F, %ah
    /* 高4位 */
    movb %al, %cl
    shrb $4, %cl
    andb $0x0F, %cl
    cmpb $10, %cl
    jb 1f
    addb $7, %cl
1:
    addb $0x30, %cl
    movw %cx, %es:(%di)
    addw $2, %di
    /* 低4位 */
    movb %al, %cl
    andb $0x0F, %cl
    cmpb $10, %cl
    jb 2f
    addb $7, %cl
2:
    addb $0x30, %cl
    movw %cx, %es:(%di)
    addw $2, %di
    popw %cx
    popw %ax
    ret

halt_loop:
    /* 显示错误提示 */
    pushw %es
    movw $0xB800, %ax
    movw %ax, %es
    movw $160*6, %di
    movw $0x4F20, %ax
    movw $80, %cx
    rep stosw
    movw $160*6+2*10, %di
    movw $0x4F45, %ax  /* E */
    stosw
    movw $0x4F52, %ax  /* R */
    stosw
    movw $0x4F52, %ax  /* R */
    stosw
    movw $0x4F4F, %ax  /* O */
    stosw
    movw $0x4F52, %ax  /* R */
    stosw
    movw $0x4F20, %ax  /* space */
    stosw
    movw $0x4F4F, %ax  /* O */
    stosw
    movw $0x4F43, %ax  /* C */
    stosw
    movw $0x4F43, %ax  /* C */
    stosw
    movw $0x4F55, %ax  /* U */
    stosw
    movw $0x4F52, %ax  /* R */
    stosw
    movw $0x4F52, %ax  /* R */
    stosw
    movw $0x4F45, %ax  /* E */
    stosw
    movw $0x4F44, %ax  /* D */
    stosw
    popw %es
    /* 开中断+轮询键盘: 按任意键重启 */
    sti
1:
    movb $0x01, %ah
    int $0x16
    jz 1b
    movb $0x00, %ah
    int $0x16
    movb $0xFE, %al
    outb %al, $0x64
2:
    hlt
    jmp 2b

/* ==========================================================================
 * print_str: 直接写VGA显存(0xB8000)打印字符串, 不依赖INT10
 * 入参: DS:SI
 * ========================================================================== */
print_str:
    pusha
    push %es
    movw $0xB800, %ax
    movw %ax, %es
1:
    lodsb
    testb %al, %al
    jz 2f
    cmpb $'\n', %al
    je 3f
    cmpb $'\r', %al
    je 1b
    /* 先保存字符(避免计算偏移覆盖%al) */
    movb %al, %cl
    /* 计算显存偏移: (row*80+col)*2 */
    movzbl vga_col, %edx
    movzbl vga_row, %eax
    imull $80, %eax, %eax
    addl %edx, %eax
    shll $1, %eax
    movl %eax, %edi
    movb $0x07, %ch          /* 白字黑底 */
    movw %cx, %es:(%edi)
    incb vga_col
    cmpb $80, vga_col
    jb 1b
    movb $0, vga_col
    incb vga_row
    jmp 1b
3:
    movb $0, vga_col
    incb vga_row
    jmp 1b
2:
    pop %es
    popa
    ret

/* ==========================================================================
 * print_hex8: 打印AL的两位hex (实模式VGA直写)
 * 入参: AL
 * ========================================================================== */
print_hex8:
    pusha
    push %es
    movw $0xB800, %dx
    movw %dx, %es
    /* V4.94c修复: 原movb %al,%ah后依赖AH跨hex_digit调用保持,
       但hex_digit内部用EAX计算VGA偏移(movzbl vga_row,%eax等)
       →AH被破坏→低4位打印错误(实测0x12→"10", 0xC6→"C0").
       改用CL保存原值(hex_digit不碰ECX), 两次调用间恢复AH. */
    movb %al, %cl
    movb %cl, %ah
    /* 高4位 */
    movb %ah, %dl
    shrb $4, %dl
    call hex_digit
    /* 低4位 */
    movb %cl, %ah
    movb %ah, %dl
    andb $0x0F, %dl
    call hex_digit
    pop %es
    popa
    ret
hex_digit:
    cmpb $10, %dl
    jb 1f
    addb $('A' - '0' - 10), %dl
1:
    addb $'0', %dl
    movzbl vga_col, %edi
    movzbl vga_row, %eax
    imull $80, %eax, %eax
    addl %edi, %eax
    shll $1, %eax
    movb %dl, %es:(%eax)
    movb $0x07, %es:1(%eax)
    incb vga_col
    cmpb $80, vga_col
    jb 2f
    movb $0, vga_col
    incb vga_row
2:
    ret

/* ==========================================================================
 * print_hex16: 打印AX的四位hex
 * 入参: AX
 * ========================================================================== */
print_hex16:
    push %eax
    movb %ah, %al
    call print_hex8
    pop %eax
    push %eax
    movb %al, %ah
    /* V4.94c: 删冗余movb %al,%al(无操作), 省2字节stage2空间 */
    call print_hex8
    pop %eax
    ret

/* ==========================================================================
 * nibble_to_char: AL的低4位转hex字符
 * 入参: AL (低4位)
 * 出参: AL (hex字符)
 * ========================================================================== */
nibble_to_char:
    andb $0x0F, %al
    cmpb $10, %al
    jb 1f
    addb $('A' - '0' - 10), %al
1:
    addb $'0', %al
    ret

/* ==========================================================================
 * print_dec32: 打印32位无符号十进制 (INT10)
 * 入参: EAX
 * ========================================================================== */
print_dec32:
    /* 打印32位无符号十进制到VGA显存。EBP=除数, EDI=被除数。 */
    pusha
    push %es
    movl %eax, %edi          /* V4.94d: 必须先保存被除数! 原代码先movw $0xB800,%ax会覆盖AX */
    movw $0xB800, %ax
    movw %ax, %es
    movl $1000000000, %ebp   /* 除数(从10^9到1) */
    xorl %ecx, %ecx          /* 前导零标志 */
1:
    movl %edi, %eax
    xorl %edx, %edx
    divl %ebp                /* EAX=商(当前位), EDX=余数 */
    movl %edx, %ebx          /* V4.94d: 余数存EBX(所有路径都执行, 前导零跳过路径也需更新) */
    testl %eax, %eax
    jnz 2f
    testl %ecx, %ecx
    jnz 2f
    cmpl $1, %ebp            /* 个位必须打印 */
    je 2f
    jmp 3f
2:
    movb $1, %cl             /* V4.94d: 原movl $1,%ecx(6B)精简为movb(2B), ECX已在入口xor清零 */
    addb $'0', %al
    pushl %eax
    /* 写显存 */
    movzbl vga_col, %edx
    movzbl vga_row, %eax
    imull $80, %eax, %eax
    addl %edx, %eax
    shll $1, %eax
    movl %eax, %edi
    popl %eax
    movb %al, %cl
    movb $0x07, %ch
    movw %cx, %es:(%edi)
    incb vga_col
    cmpb $80, vga_col
    jb 3f
    movb $0, vga_col
    incb vga_row
3:
    movl %ebx, %edi          /* V4.94d: 新被除数=余数(EBX保存), 原用%edx已被vga_col覆盖 */
    movl %ebp, %eax
    xorl %edx, %edx          /* 高32位清零: 除数不能放edx(edx既是被除数高位又当除数→必然溢出#DE) */
    movl $10, %esi           /* 除数10放esi: 不碰ecx(前导零标志)不碰edx(高位) */
    divl %esi                /* 0:EAX / 10 → EAX商, EDX余 */
    movl %eax, %ebp
    testl %ebp, %ebp
    jnz 1b
    pop %es
    popa
    ret

/* ==========================================================================
 * delay: 实模式延时(约0.3-0.5秒), 让调试文字可读
 * ========================================================================== */
delay:
    pusha
    movl $600000, %ecx
1:
    decl %ecx
    jnz 1b
    popa
    ret

/* ==========================================================================
 * read_slice: 分块读内核到低地址缓冲 (实模式段:偏移可表达, <1MB)
 * 入参: EBP=起始LBA, ECX=块数, EDI=目标缓冲地址
 * 每次最多16块(HDD)/32块(ISO), 防BIOS静默截断.
 * V3.82分段: 内核673KB>低区缓冲576KB(0x10000-0xA0000), 读两段:
 *   段1(SEG1_SEC块)读0x10000→保护模式搬0x100000→回实模式读段2→再搬.
 * 返回: AL=1 成功, AL=0 失败
 * ========================================================================== */
/* V3.82分段宏: 段1=低区缓冲上限(576KB)/块大小; 段2=剩余; 段2搬移目标=0x100000+段1字节 */
#if 0 /* DEBUG */
#define SEG1_SEC   (KERNEL_SECTORS)
#else
#define SEG1_SEC   1000  /* V0.10.6: 增大到1000扇区(500KB), 减少SEG2读取量. 结束地址0x8D000 < VGA显存0xA0000 */
#endif
#define SEG2_SEC   ((KERNEL_SECTORS) - (SEG1_SEC))
#define SEG2_LBA   ((KERNEL_LBA) + (SEG1_SEC))
#define SEG2_DEST  (0x00100000 + ((SEG1_SEC) << SECTOR_SHIFT))

/* V0.10.5: INT13扩展功能检测 - 真机兼容性关键
 * 调用AH=41H BX=0x55AA检测是否支持LBA扩展
 * 支持: CF=0, AH=0x30, BX=0xAA55, CX=支持的功能位
 * 不支持: CF=1 */
check_int13_ext:
    pushal
    movb boot_drive, %dl
    orb $0x80, %dl
    movb $0x41, %ah
    movw $0x55AA, %bx
    int $0x13
    jc 1f
    /* 支持LBA扩展 */
    movw $msg_int13_ok, %si
    call print_str
    jmp 2f
1:
    /* 不支持LBA扩展 */
    movw $msg_int13_no, %si
    call print_str
2:
    popal
    ret

read_kernel:
    /* V0.10.5: 先检测INT13扩展支持 */
    call check_int13_ext
    /* 读段1: 低区缓冲0x10000起, 最多576KB(0x10000+576KB=0xA0000=VGA起点, 安全) */
    movl $0x00010000, %edi      /* 缓冲基址 */
    movl $SEG1_SEC, %ecx        /* 段1块数 */
    movl $KERNEL_LBA, %ebp      /* 段1起始LBA */
    /* V4.94e回退: call read_slice会使SEG2配置可达, 但(1)SeaBIOS检测磁盘仅2016扇区,
       SEG2的LBA 1157-2250越界(AH=01); (2)当前架构是"全读完再搬", SEG2覆盖0x10000
       缓冲后保护模式搬移源数据已错. 正确架构需"读一段→搬一段→回实模式读下一段"
       (源码注释375行已写明), 或改用INT13 AH=42 LBA扩展直接读高位内存.
       V5.16: call+ret正常栈帧 + INT13独立栈. */
    call read_slice
    ret

read_seg2:
    /* 读段2: 内核剩余部分(段1搬移后复用0x10000缓冲) */
    movl $0x00010000, %edi
    movl $SEG2_SEC, %ecx
    movl $SEG2_LBA, %ebp
    call read_slice              /* V5.16: call */
    ret

read_slice:
    .code16                 /* V6.14: 回退.code16, code16gcc导致movl缺0x66前缀 */
    /* V6.44: 递归检测 - BIOS切换栈致IRET弹出垃圾CS:IP(CS=0,IP碰巧在stage2内)→递归到此处。
       先设DS=0, 恢复SS=0+SP, 远跳转到0x0800:int13_ret。
       变量在0x4000: 0x4000=ret_ip, 0x4002=saved_sp, 0x4004=in_int13。 */
    xorw %ax, %ax
    movw %ax, %ds
    cmpb $1, 0x4004
    jne 1f
    movb $0, 0x4004
    movw %ax, %ss              /* SS=0 */
    movw 0x4002, %sp            /* 恢复SP */
    pushw $0x0800
    pushw 0x4000                 /* ret_ip(=int13_ret-0x8000) */
    lret
1:
    pushal
    cli
    /* V0.10.6调试: 进度标记1=进入read_slice */
    movb $1, 0x5000
    /* 初始化DAP: size=16, sectors=1(每次读1扇区) */
    movb $0x10, dap_packet
    movw $1, dap_sectors
    /* V6.13: 循环入口移到最前, 防入口落在jz指令中间导致解码错位 */
3:
    cli
    /* V0.10.6调试: 进度标记2=进入循环 */
    movb $2, 0x5000
    # V0.10.5: 每64扇区执行一次磁盘重置 - 临时禁用调试
    #pushl %eax
    #pushl %ecx
    #movl %ecx, %eax
    #andl $0x3F, %eax        # 每64次
    #cmpl $0, %eax
    #jne rs_skip_reset
    # 磁盘重置: AH=00H, DL=驱动器号
    #movb boot_drive, %dl
    #orb $0x80, %dl
    #movb $0x00, %ah
    #sti
    #int $0x13
    #cli
#rs_skip_reset:
    #popl %ecx
    #popl %eax
    /* 设置DAP缓冲区地址: segment=EDI>>4, offset=EDI&0xF (低4位!)
       V5.22修复: 原offset=EDI&0xFFFF致物理地址=段*16+偏移重复计算,
       EDI=0x10200时算出0x10400(错), 第一次EDI=0x10000碰巧正确(低16位=0). */
    movl %edi, %eax
    movl %eax, %edx
    andl $0xF, %edx
    movw %dx, dap_offset
    shrl $4, %eax
    movw %ax, dap_segment
    /* 设置DAP LBA(64位): 低32位=EBP, 高32位=0 */
    movl %ebp, dap_lba
    movl $0, dap_lba+4
    /* DS:SI = dap_packet (DS=0, SI=偏移) */
    xorw %ax, %ax
    movw %ax, %ds
    movw $dap_packet, %si
    /* 设置驱动器号和功能号 */
    movb boot_drive, %dl
    orb $0x80, %dl
    movb $0x42, %ah
    /* V5.21: 全寄存器+段寄存器保护(INT13 BIOS可能破坏任何寄存器) */
    pushl %ecx
    pushl %ebp
    pushl %edi
    pushl %ebx
    pushl %esi
    pushl %edx
    pushw %gs
    pushw %fs
    pushw %es
    pushw %ds
    /* V6.44: 保存SP+返回地址到0x4000, 设置递归标志 */
    movw %sp, 0x4002
    movw $int13_ret - 0x8000, 0x4000
    movb $1, 0x4004
    /* V0.10.6调试: 进度标记4=INT13调用前 */
    movb $4, 0x5000
    sti              /* V0.10.5: 开中断，确保INT13卡住时键盘仍有响应 */
    int $0x13
int13_ret:
    cli
    movb $0, 0x4004
    /* V0.10.6调试: 进度标记5=INT13返回后 */
    movb $5, 0x5000
    /* V6.37: 不切换独立栈, 无需恢复SP */
    pushfw                  /* 保存FLAGS(含CF) */
    popw %ax
    popw %ds
    popw %es
    popw %fs
    popw %gs
    popl %edx
    popl %esi
    popl %ebx
    popl %edi
    popl %ebp
    popl %ecx
    jc 1f                       /* V6.44: LBA读取失败, 尝试CHS回退 */
    jmp 2f
1:
    /* V0.10.5: INT13 CHS回退 - 当LBA扩展不支持或失败时使用 */
    call read_sector_chs
    jc read_fail               /* CHS也失败才报错 */
2:
    cli
    movl $1, %ebx
    addl %ebx, %ebp
    movl %ebx, %eax
    shll $9, %eax
    addl %eax, %edi
    subl %ebx, %ecx
    /* V0.10.6调试: 进度标记6=循环更新完成 */
    movb $6, 0x5000
    /* V6.13: jnz代替手动jmp, 循环入口在最前不会被覆盖 */
    jnz 3b
2:
    sti                      /* V5.00: 恢复中断 */
    /* 诊断: read_slice成功返回, 写"RS"到行6 */
    pushw %es
    movw $0xB800, %ax
    movw %ax, %es
    movw $0x600, %di
    movw $('R' | 0x0F00), %es:(%di)
    movw $('S' | 0x0F00), %es:2(%di)
    popw %es
    popal
    /* V0.10.6调试: 进度标记7=read_slice返回 */
    movb $7, 0x5000
    movb $1, %al
    ret

/* V0.10.5: INT13 CHS读取回退函数
 * 输入: EBP=LBA, EDI=缓冲区地址
 * 输出: CF=0成功, CF=1失败
 * 使用INT 13H AH=02H (CHS读取)
 */
read_sector_chs:
    .code16
    pushal
    pushw %ds
    pushw %es

    /* 首先获取磁盘参数 (INT 13H AH=08H) */
    xorw %ax, %ax
    movw %ax, %ds
    movb boot_drive, %dl
    orb $0x80, %dl
    movb $0x08, %ah
    xorw %di, %di
    xorw %ax, %ax; movw %ax, %es
    int $0x13
    jc chs_fail

    /* 解析磁盘参数:
       DH=最大磁头号(0-based), CL[5:0]=每磁道扇区数, CH=柱面低8位, CL[7:6]=柱面高2位 */
    movb %dh, %bl              /* BL=最大磁头号 */
    incb %bl                   /* BL=磁头数 (1-based) */
    movb %cl, %bh
    andb $0x3F, %bh            /* BH=每磁道扇区数 */

    /* LBA转CHS:
       sector = (LBA % sectors_per_track) + 1
       head = (LBA / sectors_per_track) % num_heads
       cylinder = LBA / (sectors_per_track * num_heads) */
    movl %ebp, %eax            /* EAX=LBA */
    xorl %edx, %edx
    movzbl %bh, %ecx           /* ECX=每磁道扇区数 */
    divl %ecx                  /* EAX=LBA/sect, EDX=LBA%sect */
    movb %dl, %cl              /* CL=扇区号(0-based), 后面+1 */
    xorl %edx, %edx
    movzbl %bl, %ecx           /* ECX=磁头数 */
    divl %ecx                  /* EAX=柱面, EDX=磁头 */

    /* 构建CHS参数:
       CL = (扇区号+1) | ((柱面高2位) << 6)
       CH = 柱面低8位
       DH = 磁头 */
    movb %al, %ch              /* CH=柱面低8位 */
    movb %ah, %al              /* AL=柱面高2位(在AH中) */
    shlb $6, %al
    orb %al, %cl               /* CL |= 柱面高2位<<6 */
    addb $1, %cl               /* 扇区号+1 (1-based) */
    movb %dl, %dh              /* DH=磁头 */
    movb boot_drive, %dl
    orb $0x80, %dl
    movb $1, %al               /* 读1扇区 */
    movb $0x02, %ah            /* AH=02H 读扇区 */

    /* 设置缓冲区地址: ES:BX = EDI */
    movl %edi, %eax
    shrl $4, %eax
    movw %ax, %es
    movw %di, %bx
    andw $0xF, %bx

    /* 执行CHS读取 */
    int $0x13
    jc chs_fail

    /* 成功: 更新LBA和缓冲区地址 */
    addl $1, %ebp
    addl $512, %edi
    subl $1, %ecx              /* ECX=剩余扇区数(在调用者中) */
    clc                        /* 清除CF表示成功 */
    jmp chs_done

chs_fail:
    stc                        /* 设置CF表示失败 */
chs_done:
    popw %es
    popw %ds
    popal
    ret

read_fail:
    /* 诊断: INT13失败, 写"F"到行5列2 */
    pushw %es
    pushw %ax
    movw $0xB800, %ax
    movw %ax, %es
    movb $('F' | 0x0F), %es:0x504
    popw %ax
    popw %es
    /* V0.10.5: 显示错误代码 E03 (内核读取失败) */
    pushw %es
    movw $0xB800, %bx
    movw %bx, %es
    movb $0, vga_row
    movb $0, vga_col
    movw $msg_err_code, %si
    call print_str
    movb $('0'), %al
    call print_char
    movb $('3'), %al
    call print_char
    movb $(' '), %al
    call print_char
    popw %es
    /* 详细错误显示:
       Line1: E AH=xx D=xx LBA=xxxx
       Line2: C=xx H=xx S=xx
       Line3: BUF=xxxxxxxx REM=xxxx
    */
    pushw %es
    movw $0xB800, %bx
    movw %bx, %es
    movb $1, vga_row
    movb $0, vga_col
    /* Line1: E AH=xx D=xx LBA=xxxx */
    movw $msg_err_ah, %si
    call print_str
    movb %ah, %al
    call print_hex8
    movw $msg_err_dl, %si
    call print_str
    movb %dl, %al
    call print_hex8
    movw $msg_err_lba, %si
    call print_str
    movl %ebp, %eax
    call print_hex16
    /* Line2: C=xx H=xx S=xx */
    movw $msg_err_c, %si
    call print_str
    movb %ch, %al
    call print_hex8
    movw $msg_err_h, %si
    call print_str
    movb %dh, %al
    call print_hex8
    movw $msg_err_s, %si
    call print_str
    movb %cl, %al
    call print_hex8
    /* Line3: BUF=xxxxxxxx REM=xxxx */
    movw $msg_err_buf, %si
    call print_str
    movl %edi, %eax
    call print_hex16
    movw $msg_err_rem, %si
    call print_str
    movl %ecx, %eax
    call print_hex16
    popw %es
    /* 显示"按任意键重启"提示 */
    movb $4, vga_row
    movb $0, vga_col
    movw $msg_press_reset, %si
    call print_str
    /* 开中断+轮询键盘: 按任意键重启, 键盘始终有响应 */
    sti
1:
    movb $0x01, %ah      /* INT16 AH=01: 检测键盘缓冲区 */
    int $0x16
    jz 1b                 /* 无键则继续等待 */
    movb $0x00, %ah      /* 有键: AH=00读取并清除 */
    int $0x16
    /* 重启系统: 键盘控制器发送CPU重置命令 */
    movb $0xFE, %al
    outb %al, $0x64
2:
    hlt
    jmp 2b

read_done:
    movw $1, %ax
read_ret:
    movb %al, read_retval
    popa
    movb read_retval, %al
    ret

read_retval:
    .byte 0

/* V4.66: 读盘重试计数器 */
retry_count:
    .word 3

/* ==========================================================================
 * collect_e820: 收集内存映射，转Multiboot mmap条目存MMAP_BUFFER
 * 同时计算mem_upper(KB)
 * ========================================================================== */
collect_e820:
    pusha
    /* 修复: read_kernel污染了ES(读内核时设为内核段), 必须重置ES=0 */
    xorw %ax, %ax
    movw %ax, %es
    xorl %ebx, %ebx
    movw $0, map_count
    movl $0, mem_upper
e820_loop:
    /* 修复: 每次循环必须重置E820缓冲地址(上次迭代被mmap转换改掉) */
    movl $E820_BUFFER, %edi
    movl $0x534D4150, %edx   /* 'SMAP' */
    movl $24, %ecx
    movl $0xE820, %eax       /* 修复: 必须完整设置EAX=0xE820, 不能只movb %ah(AL残留致BIOS异常) */
    int $0x15
    jc e820_done
    cmpl $0x534D4150, %eax
    jne e820_done

    /* 转成20字节multiboot条目存MMAP_BUFFER */
    movl $map_count, %eax
    movl $20, %ebp
    mull %ebp
    movl $MMAP_BUFFER, %edi
    addl %eax, %edi
    movl $20, %ecx
    movw %cx, %es:(%edi)          /* size=20 */
    /* 修复: 用SI指向E820缓冲(0x8200), 之前误用未初始化的SI */
    movl $E820_BUFFER, %esi
    movl %es:0(%esi), %eax
    movl %eax, %es:4(%edi)        /* base low */
    movl %es:4(%esi), %eax
    movl %eax, %es:8(%edi)        /* base high */
    movl %es:8(%esi), %eax
    movl %eax, %es:12(%edi)       /* length low */
    movl %es:12(%esi), %eax
    movl %eax, %es:16(%edi)       /* length high */
    movl %es:16(%esi), %eax
    movl %eax, %es:20(%edi)       /* type */

    /* mem_upper: type=1且base>=1MB的最大结束地址(KB) */
    cmpl $1, %es:16(%esi)
    jne e820_next
    cmpl $0x00100000, %es:0(%esi)
    jb e820_next
    movl %es:0(%esi), %eax
    addl %es:8(%esi), %eax
    shrl $10, %eax
    cmpl mem_upper, %eax
    jbe e820_next
    movl %eax, mem_upper
e820_next:
    incw map_count
    cmpl $32, map_count
    jae e820_done            /* 保护: 最多32条, 防覆盖GDT区 */
    cmpl $0, %ebx
    jne e820_loop
e820_done:
    /* 兜底: 若E820未给出1MB以上内存(mem_upper=0),
       先用INT15 AX=E801(支持大内存), 失败再用AH=88 */
    cmpl $0, mem_upper
    jne e820_ret
    /* E801: 返回 AX=1-16MB(KB), BX=16MB以上(64KB块) */
    xorw %bx, %bx
    movw $0xE801, %ax
    int $0x15
    jc e801_fail
    movzwl %ax, %eax
    movzwl %bx, %edx
    shll $6, %edx
    addl %edx, %eax
    testl %eax, %eax
    jz e801_fail
    movl %eax, mem_upper
    jmp e820_ret
e801_fail:
    movb $0x88, %ah
    int $0x15
    jc e820_ret
    movzwl %ax, %eax
    testl %eax, %eax
    jz e820_ret
    movl %eax, mem_upper
e820_ret:
    popa
    ret

map_count:
    .word 0
mem_upper:
    .long 0

/* ==========================================================================
 * find_acpi_rsdp: 查找ACPI RSDP (Root System Description Pointer)
 * 在EBDA (0x40E<<4) 和 BIOS区域 (0xE0000-0xFFFFF) 查找 "RSD PTR " 签名
 * 返回: EAX=RSDP地址 (0表示未找到)
 * ========================================================================== */
find_acpi_rsdp:
    pusha
    push %ds
    push %es
    xorw %ax, %ax
    movw %ax, %ds
    movw %ax, %es
    /* 先在EBDA中查找 (0x40E存放EBDA段地址) */
    movw 0x40E, %ax
    shlw $4, %ax
    movl %eax, %edi
    /* EBDA通常1KB，搜索前1KB */
    movl $1024, %ecx
    call rsdp_search_range
    cmpl $0, %eax
    jne far_found
    /* 在BIOS区域 0xE0000-0xFFFFF 查找 */
    movl $0xE0000, %edi
    movl $0x20000, %ecx  /* 128KB */
    call rsdp_search_range
far_found:
    movl %eax, %esi  /* 保存结果到ESI */
    pop %es
    pop %ds
    popa
    movl %esi, %eax  /* 返回结果 */
    ret

/* rsdp_search_range: 在指定范围查找RSDP签名
 * 入参: EDI=起始地址, ECX=长度(字节)
 * 返参: EAX=RSDP地址 (0表示未找到) */
rsdp_search_range:
    pushl %ecx
    pushl %edi
rsdp_loop:
    /* 检查签名 "RSD PTR " (8字节) */
    cmpl $0x20525352, %es:(%edi)    /* "RSD " */
    jne rsdp_next
    cmpl $0x52545020, %es:4(%edi)   /* "PTR " */
    jne rsdp_next
    /* 验证校验和 (前20字节和为0) */
    pushl %edi
    pushl %ecx
    xorl %eax, %eax
    xorl %ecx, %ecx
    movb $20, %cl
rsdp_checksum:
    addb %es:(%edi), %al
    incl %edi
    loop rsdp_checksum
    popl %ecx
    popl %edi
    testb %al, %al
    jnz rsdp_next
    /* 找到有效RSDP */
    movl %edi, %eax
    popl %edi
    popl %ecx
    ret
rsdp_next:
    addl $16, %edi  /* RSDP按16字节对齐 */
    subl $16, %ecx
    ja rsdp_loop
    xorl %eax, %eax  /* 未找到 */
    popl %edi
    popl %ecx
    ret

acpi_rsdp_addr:
    .long 0

/* ==========================================================================
 * VBE (VESA BIOS Extension) 图形模式支持
 * V0.10.5: 检测VBE支持，设置合适的图形模式，传递帧缓冲区信息给内核
 * ========================================================================== */

/* VBE信息缓冲区 (512字节) */
VBE_INFO_BUFFER = 0x7E00
/* VBE模式信息缓冲区 (256字节) */
VBE_MODE_BUFFER = 0x8000

/* VBE模式参数 */
vbe_mode:
    .word 0          /* 当前模式号 (0=文本模式) */
vbe_framebuffer:
    .long 0          /* 帧缓冲区物理地址 */
vbe_pitch:
    .word 0          /* 每行字节数 */
vbe_width:
    .word 0          /* 宽度 */
vbe_height:
    .word 0          /* 高度 */
vbe_bpp:
    .byte 0          /* 每像素位数 */

/* ==========================================================================
 * detect_vbe: 检测VBE支持
 * 返回: CF=0支持, CF=1不支持
 * ========================================================================== */
detect_vbe:
    pusha
    push %es
    push %di
    xorw %ax, %ax
    movw %ax, %es
    movw $VBE_INFO_BUFFER, %di
    /* 填充 "VBE2" 签名 */
    movl $0x32454256, %es:(%di)  /* "VBE2" */
    movw $0x4F00, %ax
    int $0x10
    pop %di
    pop %es
    popa
    /* 检查返回值 */
    cmpw $0x004F, %ax
    je dvbe_supported
    stc
    ret
dvbe_supported:
    clc
    ret

/* ==========================================================================
 * set_vbe_mode: 设置VBE图形模式
 * 优先选择 1024x768 32bpp, 回退 800x600 32bpp, 再回退 640x480 32bpp
 * 返回: CF=0成功, CF=1失败
 * ========================================================================== */
set_vbe_mode:
    pusha
    /* 尝试的模式列表 (VBE 2.0+ 标准模式号) */
    /* 0x118=1024x768x32, 0x115=800x600x32, 0x112=640x480x32 */
    movw $0x118, %bx
    call try_vbe_mode
    jnc svm_done
    movw $0x115, %bx
    call try_vbe_mode
    jnc svm_done
    movw $0x112, %bx
    call try_vbe_mode
    jnc svm_done
    /* 所有模式都失败 */
    stc
    jmp svm_ret
svm_done:
    clc
svm_ret:
    popa
    ret

/* ==========================================================================
 * try_vbe_mode: 尝试设置指定的VBE模式
 * 入参: BX=模式号
 * 返回: CF=0成功, CF=1失败
 * ========================================================================== */
try_vbe_mode:
    pusha
    push %es
    push %di
    /* 获取模式信息 */
    xorw %ax, %ax
    movw %ax, %es
    movw $VBE_MODE_BUFFER, %di
    movw $0x4F01, %ax
    /* CX=模式号 (BX) */
    movw %bx, %cx
    int $0x10
    cmpw $0x004F, %ax
    jne tvm_fail
    /* 检查模式属性: bit0=支持, bit3=颜色模式, bit4=图形模式, bit7=线性帧缓冲 */
    movw %es:0(%di), %ax
    testw $0x009B, %ax  /* bit0+bit3+bit4+bit7 */
    jz tvm_fail
    /* 检查每像素位数 >= 15 */
    movb %es:25(%di), %al
    cmpb $15, %al
    jb tvm_fail
    /* 保存模式信息 */
    movw %bx, vbe_mode
    movl %es:40(%di), %eax  /* 线性帧缓冲区地址 */
    movl %eax, vbe_framebuffer
    movw %es:16(%di), %ax   /* 每行字节数 */
    movw %ax, vbe_pitch
    movw %es:18(%di), %ax   /* X分辨率 */
    movw %ax, vbe_width
    movw %es:20(%di), %ax   /* Y分辨率 */
    movw %ax, vbe_height
    movb %es:25(%di), %al   /* 每像素位数 */
    movb %al, vbe_bpp
    /* 设置模式 (bit14=使用线性帧缓冲) */
    movw %bx, %bx
    orw $0x4000, %bx  /* bit14=线性帧缓冲 */
    movw $0x4F02, %ax
    int $0x10
    cmpw $0x004F, %ax
    jne tvm_fail
    pop %di
    pop %es
    popa
    clc
    ret
tvm_fail:
    pop %di
    pop %es
    popa
    stc
    ret

/* ==========================================================================
 * build_mbinfo: 构造Multiboot info (0x8F00)
 * flags: bit0(mem)+bit6(mmap)=0x41
 * ========================================================================== */
build_mbinfo:
    pusha
    /* 修复: 重置ES=0 (write到0x8F00必须ES=0) */
    xorw %ax, %ax
    movw %ax, %es
    movl $MBINFO_ADDR, %edi
    /* V0.10.5: flags bit12(framebuffer) + bit11(config_table) + bit2(cmdline) + bit0(mem) + bit6(mmap) = 0x1845 */
    movl $0x1845, %es:0(%edi)        /* flags */
    movl $640, %es:4(%edi)         /* mem_lower */
    movl mem_upper, %eax
    movl %eax, %es:8(%edi)         /* mem_upper */
    movl $0, %es:12(%edi)          /* boot_device */
    /* V6.52: 根据boot_mode设置内核命令行 */
    cmpb $1, boot_mode
    je bmi_safe
    cmpb $2, boot_mode
    je bmi_recovery
    movl $cmdline_normal, %eax
    jmp bmi_cmdline_done
bmi_safe:
    movl $cmdline_safe, %eax
    jmp bmi_cmdline_done
bmi_recovery:
    movl $cmdline_recovery, %eax
bmi_cmdline_done:
    movl %eax, %es:16(%edi)        /* cmdline */
    movl $0, %es:20(%edi)          /* mods_count */
    movl $0, %es:24(%edi)          /* mods_addr */
    movl $0, %es:28(%edi)          /* syms[0..3] */
    movl $0, %es:32(%edi)
    movl $0, %es:36(%edi)
    movl $0, %es:40(%edi)
    movw map_count, %ax
    movw %ax, %cx
    movl $20, %ebp
    mull %ebp
    movl %eax, %es:44(%edi)        /* mmap_length */
    movl $MMAP_BUFFER, %eax
    movl %eax, %es:48(%edi)        /* mmap_addr */
    /* V0.10.5: drives_length + drives_addr (0) */
    movl $0, %es:52(%edi)          /* drives_length */
    movl $0, %es:56(%edi)          /* drives_addr */
    /* V0.10.5: config_table = ACPI RSDP地址 */
    movl acpi_rsdp_addr, %eax
    movl %eax, %es:60(%edi)        /* config_table (ACPI RSDP) */
    movl $0, %es:64(%edi)          /* boot_loader_name */
    movl $0, %es:68(%edi)          /* apm_table */
    /* V0.10.5: VBE信息 */
    movl $VBE_INFO_BUFFER, %eax
    movl %eax, %es:72(%edi)        /* vbe_control_info */
    movl $VBE_MODE_BUFFER, %eax
    movl %eax, %es:76(%edi)        /* vbe_mode_info */
    movw vbe_mode, %ax
    movw %ax, %es:80(%edi)         /* vbe_mode */
    movw $0, %es:82(%edi)          /* vbe_interface_seg */
    movw $0, %es:84(%edi)          /* vbe_interface_off */
    movw $0, %es:86(%edi)          /* vbe_interface_len */
    /* V0.10.5: Framebuffer信息 */
    movl vbe_framebuffer, %eax
    movl %eax, %es:88(%edi)        /* framebuffer_addr (低32位) */
    movl $0, %es:92(%edi)          /* framebuffer_addr (高32位) */
    movw vbe_pitch, %ax
    movw %ax, %es:96(%edi)         /* framebuffer_pitch */
    movw vbe_width, %ax
    movw %ax, %es:98(%edi)         /* framebuffer_width */
    movw vbe_height, %ax
    movw %ax, %es:100(%edi)        /* framebuffer_height */
    movb vbe_bpp, %al
    movb %al, %es:102(%edi)        /* framebuffer_bpp */
    movb $1, %es:103(%edi)         /* framebuffer_type (1=RGB) */
    popa
    ret

/* ==========================================================================
 * enter_protected: 写GDT、进保护模式、跳内核
 * ========================================================================== */
enter_protected:
    /* 实模式诊断: 写"EP"到行7, 确认执行到enter_protected */
    pushw %es
    movw $0xB800, %ax
    movw %ax, %es
    movw $0x700, %di
    movw $('E' | 0x0F00), %es:(%di)
    movw $('P' | 0x0F00), %es:2(%di)
    popw %es
    /* V6.0重写: 精简标准流程, 移除A20检测(写0x0破坏IVT)、桩代码自修改、诊断延时 */
    pusha
    xorw %ax, %ax
    movw %ax, %ds
    movw %ax, %es
    popa
    /* 写GDT: null(0), code32(0x08), data32(0x10), code16(0x18,D=0用于回实模式) */
    movl $GDT_ADDR, %edi
    movl $0, %es:(%edi)
    movl $0, %es:4(%edi)
    movl $0x0000FFFF, %es:8(%edi)
    movl $0x00CF9A00, %es:12(%edi)
    movl $0x0000FFFF, %es:16(%edi)
    movl $0x00CF9200, %es:20(%edi)
    /* V6.36: 16位代码段(D=0), 回实模式前刷新CS.D */
    movl $0x0000FFFF, %es:24(%edi)
    movl $0x00009A00, %es:28(%edi)
    /* GDTR: limit=31(4描述符=32字节), base=GDT_ADDR */
    movl $GDTR_ADDR, %esi
    movw $31, %ax
    movw %ax, %ds:(%esi)
    movl $GDT_ADDR, %eax
    movl %eax, %ds:2(%esi)
    lgdtw %ds:(%esi)
    cli
    /* V6.4修复: .code16段下xorl/movl不自动加0x66前缀, EAX高16位残留垃圾
       → mov %eax,%cr0可能写完整CR0→PG位垃圾→#PF→三重故障. 手动加0x66. */
    .byte 0x66
    xor %eax, %eax
    .byte 0x66
    mov %cr0, %eax
    .byte 0x66
    or $1, %eax
    .byte 0x66
    mov %eax, %cr0
    jmp 1f
1:
    ljmp $0x0008, $protected_mode

    .code32
protected_mode:
    movw $0x10, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %fs
    movw %ax, %gs
    movw %ax, %ss
    movl $STACK_ADDR, %esp
    /* P0: 进保护模式成功 (行8) */
    movl $0xB8000+1280, %edi
    movw $('P' | 0x0F00), %es:(%edi)
    movw $('0' | 0x0F00), %es:2(%edi)
    /* 搬移SEG1: 0x10000 -> 0x100000 */
    movl $0x00010000, %esi
    movl $0x00100000, %edi
    movl $SEG1_SEC, %eax
    shll $(SECTOR_SHIFT-2), %eax
    movl %eax, %ecx
    cld
    rep movsl
    /* M1: SEG1搬移完成 (行9) */
    movl $0xB8000+1440, %edi
    movw $('M' | 0x0F00), %es:(%edi)
    movw $('1' | 0x0F00), %es:2(%edi)
    /* V6.36: 回实模式读SEG2: 先远跳转到16位代码段(0x18)刷新CS.D=0, 再清PE, 再远跳转实模式 */
    cli
    /* 远跳转到GDT 16位代码段(选择子0x18,D=0), 刷新CS缓存D位为0 */
    /* V0.10.5修复: GAS在.code32下ljmp生成16位格式致选择子=0→#GP。手动编码32位远跳转 */
    .byte 0xEA
    .long code16_switch
    .word 0x0018
    .code16
code16_switch:
    /* 在16位代码段(CS.D=0)中清PE */
    movl %cr0, %eax
    andl $0xFFFFFFFE, %eax
    movl %eax, %cr0
    /* 远跳转实模式(0x0800:rm_read_seg2). CS.D=0时0xEA是16位远跳转(offset16+selector16).
       偏移必须是rm_read_seg2-0x8000(相对段基址), 不能用绝对地址(否则物理地址=0x8000+绝对地址) */
    .byte 0xEA
    .word rm_read_seg2 - 0x8000
    .word 0x0800
    .code16
rm_read_seg2:
    xorw %ax, %ax
    movw %ax, %ss              /* V0.10.6修复: 回实模式后必须设SS=0, 否则栈在0x10:0x7C00=0x8C00 */
    movw $0x7C00, %sp       /* V6.37: 栈移到0x7C00(BIOS/DOS常用栈区域, 避免BIOS切换栈) */
    /* V6.43: 清零ESP/EFLAGS高16位(保护模式残留值可能导致BIOS INT13使用32位栈指针时地址错误,
       这可能是SEG1不递归而SEG2递归的根本原因: SEG1在进保护模式前调用, ESP干净) */
    xorl %eax, %eax
    movw %sp, %ax
    movl %eax, %esp           /* ESP高16位清零 */
    pushfw
    popw %ax
    pushw %ax
    popfw                      /* EFLAGS高16位清零(只恢复低16位) */
    xorw %ax, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %fs              /* V6.41: 回实模式后必须清零FS/GS(保护模式时FS=0x10) */
    movw %ax, %gs
    /* V0.10.6: 清零递归检测标志，避免SEG2读取时误判为递归调用 */
    movb $0, 0x4004
    /* V6.45: 显式加载IDTR为BIOS IVT(base=0,limit=0x3FF), 确保INT13调用正确处理程序 */
    movw $0x03FF, 0x9910
    movl $0x00000000, 0x9912
    lidt 0x9910
    /* V6.45: INT13 AH=00磁盘重置 - V0.10.6临时禁用，可能导致SEG2读取卡住 */
    #movb $0x00, %ah
    #movb boot_drive, %dl
    #orb $0x80, %dl
    #int $0x13
    cli
    /* R1: 回实模式成功 (行10) */
    movw $0xB800, %ax
    movw %ax, %es
    movw $0x820, %di
    movw $('R' | 0x0F00), %es:(%di)
    movw $('1' | 0x0F00), %es:2(%di)
    xorw %ax, %ax
    movw %ax, %es
    /* V0.10.5: SEG2分块读取修复 - SEG2有3.5MB但低内存缓冲只有576KB
       循环: 每次读最多576KB到0x10000→进保护模式搬移→回实模式→下一块 */
    movl $SEG2_SEC, 0x4010          /* remaining */
    movl $SEG2_LBA, 0x4014          /* current LBA */
    movl $SEG2_DEST, 0x4018         /* destination */
chunk_loop:
    movl 0x4010, %eax
    testl %eax, %eax
    jz chunk_done
    cmpl $336, %eax                /* V0.10.6: CHUNK_SEC从1152减为336(168KB), 减少保护模式切换开销 */
    jae 1f
    movl %eax, %ecx
    jmp 2f
1:
    movl $336, %ecx
2:
    movl %ecx, 0x401C          /* 保存chunk_size到内存 */
    /* V0.10.6: 每次循环开始时执行磁盘重置，恢复BIOS INT13状态 */
    movb $0x00, %ah
    movb boot_drive, %dl
    orb $0x80, %dl
    sti
    int $0x13
    cli
    /* V0.10.6调试: 显示"S2"表示进入SEG2读取循环 */
    movw $0xB800, %ax
    movw %ax, %es
    movw $0x860, %di
    movw $('S' | 0x0F00), %es:(%di)
    movw $('2' | 0x0F00), %es:2(%di)
    xorw %ax, %ax
    movw %ax, %es
    /* 读取本块到0x10000 */
    movl $0x00010000, %edi
    movl 0x4014, %ebp
    call read_slice
    testb %al, %al
    jz halt_loop
    /* V0.10.6调试: 进度标记13=read_slice返回后，准备进保护模式 */
    movb $13, 0x5000
    /* 进保护模式搬移本块 */
    cli
    movl %cr0, %eax
    orl $1, %eax
    movl %eax, %cr0
    /* V0.10.6调试: 进度标记14=CR0.PE已设置 */
    movb $14, 0x5000
    jmp 1f
1:
    /* CS.D=0，必须用 16 位远跳转（offset16 + selector16）；
     * 这里原来写 .long 会被 CPU 当成 offset16+selector16，选择子读成 0 → #GP。 */
    .byte 0xEA
    .word pm_chunk_copy
    .word 0x0008

    .code32
pm_chunk_copy:
    movw $0x10, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %fs
    movw %ax, %gs
    movw %ax, %ss
    movl $STACK_ADDR, %esp
    /* V0.10.6调试: 进度标记8=进入pm_chunk_copy */
    movb $8, 0x5000
    /* 搬移本块: 0x10000 -> destination */
    movl $0x00010000, %esi
    movl 0x4018, %edi
    movl %ecx, %eax
    shll $(SECTOR_SHIFT-2), %eax
    movl %eax, %ecx
    cld
    rep movsl
    /* V0.10.6调试: 进度标记9=搬移完成 */
    movb $9, 0x5000
    /* 回实模式读下一块 */
    cli
    .byte 0xEA
    .long code16_switch_chunk
    .word 0x0018
    .code16
code16_switch_chunk:
    /* V0.10.6调试: 进度标记10=进入code16_switch_chunk */
    movb $10, 0x5000
    movl %cr0, %eax
    andl $0xFFFFFFFE, %eax
    movl %eax, %cr0
    .byte 0xEA
    .word chunk_return - 0x8000
    .word 0x0800
    .code16
chunk_return:
    /* V0.10.6调试: 进度标记11=进入chunk_return */
    movb $11, 0x5000
    xorw %ax, %ax
    movw %ax, %ss              /* V0.10.6修复: 回实模式后必须设SS=0, 否则栈在0x10:0x7C00=0x8C00 */
    movw $0x7C00, %sp
    xorl %eax, %eax
    movw %sp, %ax
    movl %eax, %esp
    xorw %ax, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %fs
    movw %ax, %gs
    /* 更新循环变量: 用保存的chunk_size(0x401C) */
    movl 0x401C, %ecx
    movl 0x4010, %eax
    subl %ecx, %eax
    movl %eax, 0x4010
    movl 0x4014, %eax
    addl %ecx, %eax
    movl %eax, 0x4014
    movl %ecx, %eax
    shll $SECTOR_SHIFT, %eax
    addl 0x4018, %eax
    movl %eax, 0x4018
    /* V0.10.6调试: 进度标记12=循环变量更新完成 */
    movb $12, 0x5000
    jmp chunk_loop
chunk_done:
    /* 全部读取完成，进保护模式校验魔数并跳转内核 */
    cli
    movl %cr0, %eax
    orl $1, %eax
    movl %eax, %cr0
    jmp 1f
1:
    /* CS.D=0，先 16 位远跳转进入 32 位代码段 pm_final（地址 <64K）。 */
    .byte 0xEA
    .word pm_final
    .word 0x0008

    .code32
pm_final:
    movw $0x10, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %fs
    movw %ax, %gs
    movw %ax, %ss
    movl $STACK_ADDR, %esp
    /* P2: 全部搬移完成 (行12) */
    movl $0xB8000+1920, %edi
    movw $('P' | 0x0F00), %es:(%edi)
    movw $('2' | 0x0F00), %es:2(%edi)
    /* 校验内核头魔数 */
    movl $0x100000, %edi
    movl (%edi), %eax
    cmpl $MB_HEADER_MAGIC, %eax
    jne halt_loop
    /* Multiboot约定: EAX=magic, EBX=info地址 */
    movl $MB_BOOT_MAGIC, %eax
    movl $MBINFO_ADDR, %ebx
    /* 已由 16 位远跳转加载 0x08，CS.D=1；这里才能用 32 位远跳转进 1MB 内核。 */
    .byte 0xEA
    .long KERNEL_ENTRY
    .word 0x0008


/* ==========================================================================
 * enable_a20_pm: 保护模式下开启A20线(端口I/O不受模式限制).
 * V2.02修复: 仅0x92 Fast A20 + 0xEE快速A20口.
 * 真机实测"3声后长时间停留GD OK"根因: 原含KBC(8042)使能序列, 现代Dell
 * 笔记本无8042键盘控制器(由EC/SMBus模拟), inb $0x64等待输入缓冲空的
 * 循环永远死循环→引导器卡死. 去掉KBC后:
 *   0x92/0xEE为现代Intel/AMD芯片组直接支持的A20切换口, 至少一个有效.
 * 入参: 无   出参: 无(破坏eax/eflags, 已pusha保护)
 * ========================================================================== */
enable_a20_pm:
    pusha
    /* ① Fast A20: port 0x92 bit1 */
    inb $0x92, %al
    orb $0x02, %al
    outb %al, $0x92
    /* ② 快速A20口: port 0xEE 写任意值(现代芯片组A20切换) */
    movb $0x01, %al
    outb %al, $0xEE
    popa
    ret

/* ========== 只读数据 ========== */
    
.section .rodata
msg_int13_ok:
    .asciz "[INT13] LBA ext OK\n"
msg_int13_no:
    .asciz "[INT13] LBA ext NOT supported!\n"
msg_boot:
    .asciz "H2"
msg_gdt:
    .asciz "G"
msg_a20:
    .asciz "A"
msg_reading:
    .asciz "R"
msg_kernel_lba:
    .asciz " LBA="
msg_readok:
    .asciz "K"
msg_move:
    .asciz "M"
msg_prot:
    .asciz "P"
/* 详细错误显示 */
msg_err_code:
    .asciz "ERR "
msg_err_ah:
    .asciz "E AH="
msg_err_dl:
    .asciz " D="
msg_err_lba:
    .asciz " LBA="
msg_err_c:
    .asciz "\nC="
msg_err_h:
    .asciz " H="
msg_err_s:
    .asciz " S="
msg_err_buf:
    .asciz "\nBUF="
msg_err_rem:
    .asciz " REM="
/* 正式版也会走 read_fail/kernel_fail，消息不能只在 DEBUG_BOOT 下定义。 */
msg_press_reset:
    .asciz "*** BOOT FAILED - Press Ctrl+Alt+Del to reset ***"
#ifdef DEBUG_BOOT
msg_blocks:
    .asciz "b="
msg_crlf:
    .asciz "\n"
msg_jump:
    .asciz "H5"
msg_presskey:
    .asciz "K\n"
msg_g0:
    .asciz "G0\n"
msg_g1:
    .asciz "G1\n"
msg_g2:
    .asciz "G2\n"
msg_press_pm:
    .asciz "PM\n"
msg_go_pm:
    .asciz ">P\n"
msg_gd_ok:
    .asciz "GD OK\n"
msg_gd_bad:
    .asciz "GD BAD\n"
#endif
/* V6.52: HepuBoot引导菜单字符串 */
menu_title:
    .asciz "=== HepuBoot 引导菜单 ==="
menu_opt1:
    .asciz " 1. 正常模式 (默认)"
menu_opt2:
    .asciz " 2. 安全模式 (VGA 640x480)"
menu_opt3:
    .asciz " 3. 恢复模式 (文本 80x25)"
menu_prompt:
    .asciz "按 1/2/3 选择，Enter 默认，ESC 取消: "
menu_safe_msg:
    .asciz "[安全模式] "
menu_recovery_msg:
    .asciz "[恢复模式] "
/* V6.52: 内核命令行字符串 */
cmdline_normal:
    .asciz ""
cmdline_safe:
    .asciz "hepu.safe=1"
cmdline_recovery:
    .asciz "hepu.recovery=1"

    .section .bss
boot_drive:
    .byte 0
vga_row:
    .byte 0
vga_col:
    .byte 0
/* V4.95: INT13 AH=42 LBA扩展磁盘地址包(DAP), 替换CHS以支持>2016扇区.
   size字段(0x10)在read_slice运行时设置, 故整体放.bss */
dap_packet:
    .byte 0                 /* DAP大小=16(运行时设置) */
    .byte 0                 /* 保留 */
dap_sectors:
    .word 0                 /* 要读的扇区数 */
dap_offset:
    .word 0                 /* 缓冲偏移 */
dap_segment:
    .word 0                 /* 缓冲段 */
dap_lba:
    .quad 0                 /* 64位LBA */
saved_ret_ip:
    .word 0                 /* V5.06: read_slice返回地址(BIOS可能破坏FS,改用内存) */
saved_sp:
    .word 0                 /* V6.36: INT13前原栈指针(BIOS可能破坏BP,不依赖BP寄存器) */
/* V6.38: INT13包装器 - BIOS切换栈导致IRET返回地址错误, 用包装器保护 */
orig_int13_ip:
    .word 0
orig_int13_cs:
    .word 0
wrapper_saved_sp:
    .word 0
/* V6.39: INT13递归检测 - BIOS切换栈导致IRET返回错误地址→递归到read_slice。
   在INT13前保存返回地址和栈指针, read_slice入口检测递归, 若递归则恢复栈并跳回正确地址 */
int13_ret_ip:
    .word 0
int13_saved_sp:
    .word 0
in_int13:
    .byte 0
/* V6.52: HepuBoot引导菜单 - F8呼出，正常/安全/恢复模式 */
boot_mode:
    .byte 0                 /* 0=正常, 1=安全(VGA), 2=恢复(文本) */

/* V6.52: 引导菜单函数放在文件末尾，避免影响前面关键代码的地址布局 */
.section .text
/* ==========================================================================
 * check_f8_and_menu - 检测F8键并显示引导菜单
 * ========================================================================== */
check_f8_and_menu:
    pusha
    push %ds
    push %es
    xorw %ax, %ax
    movw %ax, %ds
    movw %ax, %es
    /* 检测键盘缓冲区是否有键 (INT16 AH=01) */
    movb $0x01, %ah
    int $0x16
    jz cf8_done
    /* 有键，读取键值 (INT16 AH=00) */
    movb $0x00, %ah
    int $0x16
    /* 检查是否是F8 (扫描码0x42在AH) */
    cmpb $0x42, %ah
    jne cf8_done
    /* 是F8，显示引导菜单 */
    call show_boot_menu
cf8_done:
    pop %es
    pop %ds
    popa
    ret

/* ==========================================================================
 * show_boot_menu - 显示HepuBoot引导菜单，处理用户选择
 * ========================================================================== */
show_boot_menu:
    pusha
    /* 清屏 */
    movw $0xB800, %ax
    movw %ax, %es
    xorw %di, %di
    movw $2000, %cx
    movw $0x0720, %ax
    rep stosw
    movb $0, vga_row
    movb $0, vga_col
    /* 显示标题 */
    movw $menu_title, %si
    call print_str
    movb $'\n', %al
    call print_char
    movb $'\n', %al
    call print_char
    /* 显示选项1 */
    movw $menu_opt1, %si
    call print_str
    movb $'\n', %al
    call print_char
    /* 显示选项2 */
    movw $menu_opt2, %si
    call print_str
    movb $'\n', %al
    call print_char
    /* 显示选项3 */
    movw $menu_opt3, %si
    call print_str
    movb $'\n', %al
    call print_char
    movb $'\n', %al
    call print_char
    /* 显示提示 */
    movw $menu_prompt, %si
    call print_str
    /* 等待用户按键 */
    movb $0x00, %ah
    int $0x16
    /* 处理选择 */
    cmpb $'1', %al
    je sbm_normal
    cmpb $'2', %al
    je sbm_safe
    cmpb $'3', %al
    je sbm_recovery
    cmpb $0x1B, %al
    je sbm_normal
sbm_normal:
    movb $0, boot_mode
    jmp sbm_done
sbm_safe:
    movb $1, boot_mode
    jmp sbm_done
sbm_recovery:
    movb $2, boot_mode
sbm_done:
    /* 清屏 */
    movw $0xB800, %ax
    movw %ax, %es
    xorw %di, %di
    movw $2000, %cx
    movw $0x0720, %ax
    rep stosw
    movb $0, vga_row
    movb $0, vga_col
    /* 安全/恢复模式提示 */
    cmpb $1, boot_mode
    jne sbm_check_rec
    movw $menu_safe_msg, %si
    call print_str
    jmp sbm_finish
sbm_check_rec:
    cmpb $2, boot_mode
    jne sbm_finish
    movw $menu_recovery_msg, %si
    call print_str
sbm_finish:
    popa
    ret

/* ==========================================================================
 * print_char - 打印单个字符 (实模式VGA直写)
 * ========================================================================== */
print_char:
    pusha
    push %es
    movw $0xB800, %ax
    movw %ax, %es
    cmpb $'\n', %al
    je pc_newline
    /* 普通字符 */
    movb %al, %cl
    movzbl vga_col, %edx
    movzbl vga_row, %eax
    imull $80, %eax, %eax
    addl %edx, %eax
    shll $1, %eax
    movl %eax, %edi
    movb $0x07, %ch
    movw %cx, %es:(%edi)
    incb vga_col
    cmpb $80, vga_col
    jb pc_done
    movb $0, vga_col
    incb vga_row
    jmp pc_done
pc_newline:
    movb $0, vga_col
    incb vga_row
pc_done:
    pop %es
    popa
    ret

/* ==========================================================================
 * V6.52: 引导失败计数与自动恢复
 * 使用固定内存区域 0x4020-0x4023 存储:
 *   0x4020: magic (2字节) = 0x4850 ("HP")
 *   0x4022: fail_count (1字节) = 连续失败次数
 *   0x4023: reserved
 * 行为: 启动时读取，fail_count>=3则自动进恢复模式并清零；否则fail_count++写回。
 *       内核成功启动后通过写0x4022=0清零。
 * ========================================================================== */
check_boot_fail_count:
    pusha
    push %ds
    push %es
    xorw %ax, %ax
    movw %ax, %ds
    movw %ax, %es
    /* 检查magic */
    movw 0x4020, %ax
    cmpw $0x4850, %ax  /* "HP" */
    je cbfc_have_magic
    /* 首次启动，初始化magic和计数 */
    movw $0x4850, 0x4020
    movb $0, 0x4022
    jmp cbfc_done
cbfc_have_magic:
    /* 读取失败计数 */
    movb 0x4022, %al
    cmpb $3, %al
    jb cbfc_increment
    /* 连续失败>=3次，自动进入恢复模式 */
    movb $2, boot_mode
    /* 清零计数 */
    movb $0, 0x4022
    /* 显示恢复模式提示 */
    movw $0xB800, %ax
    movw %ax, %es
    movw $160*3+2*0, %di
    movw $0x4F20, %ax  /* 红底白字 */
    movw $80, %cx
    rep stosw
    movw $160*3+2*5, %di
    movw $0x4F5B, %ax  /* [ */
    stosw
    movw $0x4F53, %ax  /* S */
    stosw
    movw $0x4F41, %ax  /* A */
    stosw
    movw $0x4F46, %ax  /* F */
    stosw
    movw $0x4F45, %ax  /* E */
    stosw
    movw $0x4F5D, %ax  /* ] */
    stosw
    movw $0x4F20, %ax
    stosw
    movw $0x4F41, %ax  /* A */
    stosw
    movw $0x4F55, %ax  /* U */
    stosw
    movw $0x4F54, %ax  /* T */
    stosw
    movw $0x4F4F, %ax  /* O */
    stosw
    movw $0x4F2D, %ax  /* - */
    stosw
    movw $0x4F52, %ax  /* R */
    stosw
    movw $0x4F45, %ax  /* E */
    stosw
    movw $0x4F43, %ax  /* C */
    stosw
    movw $0x4F4F, %ax  /* O */
    stosw
    movw $0x4F56, %ax  /* V */
    stosw
    movw $0x4F45, %ax  /* E */
    stosw
    movw $0x4F52, %ax  /* R */
    stosw
    movw $0x4F59, %ax  /* Y */
    stosw
    jmp cbfc_done
cbfc_increment:
    /* 递增计数 */
    incb %al
    movb %al, 0x4022
cbfc_done:
    pop %es
    pop %ds
    popa
    ret

/* ==========================================================================
 * read_single_sector: 读取单个扇区 (简化版，无递归检测)
 * 入参: EDI=目标地址, EBP=LBA
 * 返参: CF=0成功, CF=1失败
 * ========================================================================== */
read_single_sector:
    pusha
    pushl %edi
    pushl %ebp
    push %ds
    push %es
    /* 初始化DAP */
    xorw %ax, %ax
    movw %ax, %ds
    movb $0x10, dap_packet
    movw $1, dap_sectors
    /* 设置缓冲区地址 */
    movl %edi, %eax
    movl %eax, %edx
    andl $0xF, %edx
    movw %dx, dap_offset
    shrl $4, %eax
    movw %ax, dap_segment
    /* 设置LBA */
    movl %ebp, dap_lba
    movl $0, dap_lba+4
    /* 调用INT13 AH=42 */
    movw $dap_packet, %si
    movb boot_drive, %dl
    orb $0x80, %dl
    movb $0x42, %ah
    int $0x13
    pop %es
    pop %ds
    popl %ebp
    popl %edi
    popa
    ret

/* ==========================================================================
 * write_single_sector: 写入单个扇区 (简化版)
 * 入参: EDI=源地址, EBP=LBA
 * 返参: CF=0成功, CF=1失败
 * ========================================================================== */
write_single_sector:
    pusha
    pushl %edi
    pushl %ebp
    push %ds
    push %es
    /* 初始化DAP */
    xorw %ax, %ax
    movw %ax, %ds
    movb $0x10, dap_packet
    movw $1, dap_sectors
    /* 设置缓冲区地址 */
    movl %edi, %eax
    movl %eax, %edx
    andl $0xF, %edx
    movw %dx, dap_offset
    shrl $4, %eax
    movw %ax, dap_segment
    /* 设置LBA */
    movl %ebp, dap_lba
    movl $0, dap_lba+4
    /* 调用INT13 AH=43 */
    movw $dap_packet, %si
    movb boot_drive, %dl
    orb $0x80, %dl
    movb $0x43, %ah
    int $0x13
    pop %es
    pop %ds
    popl %ebp
    popl %edi
    popa
    ret
