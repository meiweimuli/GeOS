/* vectors.S — 异常向量表（区分 EL1/EL0，支持 syscall 的 EL0 降权返回） */
.section .text

.macro SAVE_EL1
    sub  sp, sp, #272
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
    str  x30,      [sp, #240]
    add  x1, sp, #272
    str  x1, [sp, #248]
    mrs  x1, ELR_EL1
    mrs  x2, SPSR_EL1
    stp  x1, x2, [sp, #256]
.endm

.macro SAVE_EL0
    sub  sp, sp, #272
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
    str  x30,      [sp, #240]
    mrs  x1, sp_el0
    str  x1, [sp, #248]
    mrs  x1, ELR_EL1
    mrs  x2, SPSR_EL1
    stp  x1, x2, [sp, #256]
.endm

.macro RESTORE_EL1
    ldp  x0,  x1,  [sp, #0]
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
    ldp  x1,  x2,  [sp, #256]
    msr  ELR_EL1, x1
    msr  SPSR_EL1, x2
    add  sp, sp, #272
    eret
.endm

.macro RESTORE_EL0
    ldp  x0,  x1,  [sp, #0]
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
    ldp  x1,  x2,  [sp, #256]
    msr  ELR_EL1, x1
    msr  SPSR_EL1, x2
    ldr  x1, [sp, #248]
    msr  sp_el0, x1
    add  sp, sp, #272
    eret
.endm

.balign 0x800
.global exception_vectors
exception_vectors:
    .balign 0x80; b common_sync_el1  /* 0x000 */
    .balign 0x80; b common_irq_el1  /* 0x080 */
    .balign 0x80; b common_sync_el1  /* 0x100 */
    .balign 0x80; b common_sync_el1  /* 0x180 */
    .balign 0x80; b common_sync_el1  /* 0x200 */
    .balign 0x80; b common_irq_el1  /* 0x280 */
    .balign 0x80; b common_sync_el1  /* 0x300 */
    .balign 0x80; b common_sync_el1  /* 0x380 */
    .balign 0x80; b common_sync_el0  /* 0x400 EL0 同步（svc） */
    .balign 0x80; b common_irq_el0  /* 0x480 EL0 IRQ */
    .balign 0x80; b common_sync_el1  /* 0x500 */
    .balign 0x80; b common_sync_el1  /* 0x580 */
    .balign 0x80; b common_sync_el0  /* 0x600 */
    .balign 0x80; b common_irq_el0  /* 0x680 */
    .balign 0x80; b common_sync_el1  /* 0x700 */
    .balign 0x80; b common_sync_el1  /* 0x780 */

common_sync_el1:
    SAVE_EL1
    mov  x0, sp
    mov  x1, #0
    bl   handle_exception
    RESTORE_EL1

common_irq_el1:
    SAVE_EL1
    mov  x0, sp
    mov  x1, #0
    bl   handle_irq
    RESTORE_EL1

common_sync_el0:
    SAVE_EL0
    mov  x0, sp
    bl   handle_syscall
    RESTORE_EL0

common_irq_el0:
    SAVE_EL0
    mov  x0, sp
    mov  x1, #0
    bl   handle_irq
    RESTORE_EL0

/* 供 proc.c 首次切入用户线程：sp 已指向 pt_regs，直接恢复并 eret 到 EL0 */
.global ret_from_fork
ret_from_fork:
    RESTORE_EL0
