    /* vectors.S — ARM64 异常向量表 + 通用异常入口
   ARM64 规定：发生异常时，CPU 根据"异常来自哪个 EL / 用哪个栈指针"
   自动跳到向量表里对应的入口。整张表 16 个入口，每个 0x80(128) 字节，
   表基址必须 2KB 对齐（写入 VBAR_EL1）。
   16 个入口的顺序严格固定为：
     0x000 同步/IRQ/FIQ/SError，来自 EL1 且使用 SP_EL0
     0x200 同步/IRQ/FIQ/SError，来自 EL1 且使用 SP_EL1（内核自身崩溃走这里）
     0x400 同步/IRQ/FIQ/SError，来自 EL0 (AArch64)
     0x600 同步/IRQ/FIQ/SError，来自 EL0 (AArch32) */

.section .text

    /* 通用异常入口宏：
   在栈上构造一个 struct pt_regs（与 kernel.c 里的结构一一对应），
   然后调用 C 函数 handle_exception(regs, type)。
   参数 type：异常类别编号（见下方 0..15）。 */
.macro EXCEPTION_ENTRY type
    /* 在栈上预留 34*8 = 272 字节存放寄存器现场 */
    sub  sp, sp, #272

    /* 依次保存通用寄存器 x0..x30（每对用一条 stp） */
    stp  x0,  x1,  [sp, #0]
    stp  x2,  x3,  [sp, #16]
    stp  x4,  x5,  [sp, #32]
    stp  x6,  x7,  [sp, #48]
    stp  x8,  x9,  [sp, #64]
    stp  x10, x11, [sp, #80]
    stp  x12, x13, [sp, #96]
    stp  x14, x15, [sp, #112]
    stp  x16, x17, [sp, #128]
    stp  x18, x19, [sp, #144]
    stp  x20, x21, [sp, #160]
    stp  x22, x23, [sp, #176]
    stp  x24, x25, [sp, #192]
    stp  x26, x27, [sp, #208]
    stp  x28, x29, [sp, #224]
    str  x30,      [sp, #240]      /* x30 = 返回地址 LR */

    /* 保存进入异常那一刻的 SP（即当前 sp + 272） */
    add  x1, sp, #272
    str  x1, [sp, #248]

    /* 保存返回地址 ELR_EL1 与处理器状态 SPSR_EL1 */
    mrs  x1, ELR_EL1
    mrs  x2, SPSR_EL1
    stp  x1, x2, [sp, #256]

    /* 调用 C 处理函数：x0 = regs 指针（即当前 sp），x1 = type */
    mov  x0, sp
    mov  x1, #\type
    bl   handle_exception

    /* handle_exception 不应返回；若返回则原地死循环 */
    b    .
.endm

    /* 表基址 2KB 对齐（VBAR_EL1 要求 bits[10:0] = 0） */
.balign 0x800
.global exception_vectors
exception_vectors:
    .balign 0x80
    EXCEPTION_ENTRY 0    /* 0x000 同步异常，来自 EL1 / SP_EL0 */
    .balign 0x80
    EXCEPTION_ENTRY 1    /* 0x080 IRQ */
    .balign 0x80
    EXCEPTION_ENTRY 2    /* 0x100 FIQ */
    .balign 0x80
    EXCEPTION_ENTRY 3    /* 0x180 SError */

    .balign 0x80
    EXCEPTION_ENTRY 4    /* 0x200 同步异常，来自 EL1 / SP_EL1（内核崩溃） */
    .balign 0x80
    EXCEPTION_ENTRY 5    /* 0x280 IRQ */
    .balign 0x80
    EXCEPTION_ENTRY 6    /* 0x300 FIQ */
    .balign 0x80
    EXCEPTION_ENTRY 7    /* 0x380 SError */

    .balign 0x80
    EXCEPTION_ENTRY 8    /* 0x400 同步异常，来自 EL0 (AArch64) */
    .balign 0x80
    EXCEPTION_ENTRY 9    /* 0x480 IRQ */
    .balign 0x80
    EXCEPTION_ENTRY 10   /* 0x500 FIQ */
    .balign 0x80
    EXCEPTION_ENTRY 11   /* 0x580 SError */

    .balign 0x80
    EXCEPTION_ENTRY 12   /* 0x600 同步异常，来自 EL0 (AArch32) */
    .balign 0x80
    EXCEPTION_ENTRY 13   /* 0x680 IRQ */
    .balign 0x80
    EXCEPTION_ENTRY 14   /* 0x700 FIQ */
    .balign 0x80
    EXCEPTION_ENTRY 15   /* 0x780 SError */