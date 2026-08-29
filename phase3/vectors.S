    /* vectors.S — 异常向量表（表内 b 跳转 + 表外通用桩，满足 128 字节限制）
   每入口先 mov x1,#type 再 b 到桩，桩内 SAVE 后从栈回取 type，保证槽位编号不丢失 */

.section .text

    /* 通用现场保存 / 恢复（供桩复用）。
   布局：x[0..30]@0..248 + sp@248 + pc(ELR)@256 + pstate(SPSR)@264 = 272B，
   与 kernel.c 的 struct pt_regs 严格对应 */
.macro SAVE_REGS
    sub  sp, sp, #272              /* 预留 272 字节（34*8）现场区 */
    stp  x0,  x1,  [sp, #0]        /* 保存 x0-x30，每对一条 stp */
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
    str  x30,      [sp, #240]      /* x30(LR) 单独存 @240 */
    add  x1, sp, #272              /* 进入异常前的 SP = 当前 sp + 272 */
    str  x1, [sp, #248]            /* 存 @248 */
    mrs  x1, ELR_EL1               /* 返回地址（异常处 PC） */
    mrs  x2, SPSR_EL1              /* 处理器状态（含 DAIF/EL） */
    stp  x1, x2, [sp, #256]        /* pc@p256, pstate@p264 */
.endm

    /* 恢复现场：SAVE 的逆过程，从栈读回寄存器后 eret */
.macro RESTORE_REGS
    ldp  x0,  x1,  [sp, #0]        /* 逆序读回 x0-x30 */
    ldp  x2,  x3,  [sp, #16]
    ldp  x4,  x5,  [sp, #32]
    ldp  x6,  x7,  [sp, #48]
    ldp  x8,  x9,  [sp, #64]
    ldp  x10, x11, [sp, #80]
    ldp  x12, x13, [sp, #96]
    ldp  x14, x15, [sp, #112]
    ldp  x16, x17, [sp, #128]
    ldp  x18, x19, [sp, #144]
    ldp  x20, x21, [sp, #160]
    ldp  x22, x23, [sp, #176]
    ldp  x24, x25, [sp, #192]
    ldp  x26, x27, [sp, #208]
    ldp  x28, x29, [sp, #224]
    ldr  x30,      [sp, #240]
    ldp  x1,  x2,  [sp, #256]      /* 恢复 ELR(PC) 与 SPSR */
    msr  ELR_EL1, x1
    msr  SPSR_EL1, x2
    add  sp, sp, #272              /* 回收现场区 */
    eret                            /* 跳回被中断处，按 SPSR 切换 EL */
.endm

    /* 2KB 对齐的向量表：每入口 mov x1,#slot; b 桩 */
.balign 0x800
.global exception_vectors
exception_vectors:
    .balign 0x80; mov x1, #0;  b common_sync /* 0x000 同步 EL1/SP0 */
    .balign 0x80; mov x1, #1;  b common_irq  /* 0x080 IRQ    EL1/SP0 */
    .balign 0x80; mov x1, #2;  b common_sync /* 0x100 FIQ */
    .balign 0x80; mov x1, #3;  b common_sync /* 0x180 SError */
    .balign 0x80; mov x1, #4;  b common_sync /* 0x200 同步 EL1/SP1 */
    .balign 0x80; mov x1, #5;  b common_irq  /* 0x280 IRQ    EL1/SP1 —— 定时器走这里 */
    .balign 0x80; mov x1, #6;  b common_sync /* 0x300 FIQ */
    .balign 0x80; mov x1, #7;  b common_sync /* 0x380 SError */
    .balign 0x80; mov x1, #8;  b common_sync /* 0x400 同步 EL0 */
    .balign 0x80; mov x1, #9;  b common_irq  /* 0x480 IRQ    EL0 */
    .balign 0x80; mov x1, #10; b common_sync /* 0x500 FIQ */
    .balign 0x80; mov x1, #11; b common_sync /* 0x580 SError */
    .balign 0x80; mov x1, #12; b common_sync /* 0x600 同步 EL0 A32 */
    .balign 0x80; mov x1, #13; b common_irq  /* 0x680 IRQ */
    .balign 0x80; mov x1, #14; b common_sync /* 0x700 FIQ */
    .balign 0x80; mov x1, #15; b common_sync /* 0x780 SError */

    /* 表外通用桩（不受 128 字节限制） */
common_sync:
    SAVE_REGS
    ldr  x1, [sp, #8]       /* 恢复入口设置的真实 type（SAVE 已把原 x1 存到 [sp,#8]） */
    mov  x0, sp
    bl   handle_exception
    b    . /* 不返回 */

common_irq:
    SAVE_REGS
    ldr  x1, [sp, #8]
    mov  x0, sp
    bl   handle_irq
    RESTORE_REGS