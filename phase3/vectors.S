// vectors.S — 异常向量表（每入口仅一条 b 指令，满足 128 字节限制）
// 表后是两个通用处理桩：common_sync（停机）与 common_irq（可返回）

.section .text

// ---- 通用现场保存 / 恢复（供桩复用） ----
.macro SAVE_REGS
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

.macro RESTORE_REGS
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

// 2KB 对齐的向量表：每入口仅一条 b 指令，其余用 .balign 填充
.balign 0x800
.global exception_vectors
exception_vectors:
    .balign 0x80; b common_sync // 0x000 同步 EL1/SP0
    .balign 0x80; b common_irq  // 0x080 IRQ    EL1/SP0
    .balign 0x80; b common_sync // 0x100 FIQ
    .balign 0x80; b common_sync // 0x180 SError
    .balign 0x80; b common_sync // 0x200 同步 EL1/SP1
    .balign 0x80; b common_irq  // 0x280 IRQ    EL1/SP1 ← 定时器
    .balign 0x80; b common_sync // 0x300 FIQ
    .balign 0x80; b common_sync // 0x380 SError
    .balign 0x80; b common_sync // 0x400 同步 EL0
    .balign 0x80; b common_irq  // 0x480 IRQ    EL0
    .balign 0x80; b common_sync // 0x500 FIQ
    .balign 0x80; b common_sync // 0x580 SError
    .balign 0x80; b common_sync // 0x600 同步 EL0 A32
    .balign 0x80; b common_irq  // 0x680 IRQ
    .balign 0x80; b common_sync // 0x700 FIQ
    .balign 0x80; b common_sync // 0x780 SError

// ---- 通用桩（位于表外，不受 128 字节限制） ----
common_sync:
    SAVE_REGS
    mov  x0, sp
    // x1 保留为 0（type 占位）
    mov  x1, #0
    bl   handle_exception
    b    . // 不返回

common_irq:
    SAVE_REGS
    mov  x0, sp
    mov  x1, #0
    bl   handle_irq
    RESTORE_REGS
