    /* vectors.S — 异常向量表（区分 EL1/EL0，支持 syscall 的 EL0 降权返回） */
.section .text

    /* 保存现场（EL1 陷入）：把 34 个寄存器压到内核栈上，构成 struct pt_regs。
   布局：x[0..30]@0..248 + sp@248 + pc(ELR)@256 + pstate(SPSR)@264 = 272B
   与 pt_regs.h 的 struct 严格对应 */
.macro SAVE_EL1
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

    /* 保存现场（EL0 陷入）：与 SAVE_EL1 几乎相同，
   唯一区别：SP 取自 sp_el0（用户栈指针），EL1 情形用 add 计算 */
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
    mrs  x1, sp_el0               /* EL0 陷入时用户 SP 在 sp_el0，需单独保存 */
    str  x1, [sp, #248]
    mrs  x1, ELR_EL1
    mrs  x2, SPSR_EL1
    stp  x1, x2, [sp, #256]
.endm

    /* 恢复现场（回到 EL1）：SAVE 的逆过程，从栈读回寄存器后 eret。
   注意：ldp 恢复 x0/x1 后还要用 x0/x1 暂存 ELR/SPSR 写入系统寄存器，
   这会破坏刚恢复的用户 x0/x1 —— 因此最后再从栈上重新载入 x0/x1。
   （Phase 6 修复：此前直接用 ldp x1,x2,[sp,#256] 会拿 pstate/pc 覆盖用户 x1/x2） */
.macro RESTORE_EL1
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
    ldr  x0,  [sp, #256]           /* 暂存 ELR（返回地址）到 x0 */
    ldr  x1,  [sp, #264]           /* 暂存 SPSR（处理器状态）到 x1 */
    msr  ELR_EL1, x0               /* 写回 ELR */
    msr  SPSR_EL1, x1              /* 写回 SPSR */
    ldp  x0,  x1,  [sp, #0]        /* 重新载入用户 x0,x1（覆盖刚才的暂存值） */
    add  sp, sp, #272              /* 回收现场区 */
    eret                            /* 跳回被中断处，按 SPSR 切换 EL */
.endm

    /* 恢复现场（回到 EL0）：在 RESTORE_EL1 基础上，额外恢复 sp_el0（用户栈指针）。
       同样在最后重新载入用户 x0/x1，避免用 x0/x1 写 ELR/SPSR/sp_el0 时破坏它们 */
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
    ldr  x0,  [sp, #248]           /* 暂存用户 SP 到 x0 */
    msr  sp_el0, x0                /* 写回 sp_el0，用户程序栈不丢 */
    ldr  x0,  [sp, #256]           /* 暂存 ELR 到 x0 */
    ldr  x1,  [sp, #264]           /* 暂存 SPSR 到 x1 */
    msr  ELR_EL1, x0
    msr  SPSR_EL1, x1
    ldp  x0,  x1,  [sp, #0]        /* 重新载入用户 x0,x1（覆盖暂存值） */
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
    mov  x1, #0
    /* Phase 6：EL0 同步异常统一走 handle_exception（SVC 与用户 fault 都在里面区分）。
       phase5 直接调 handle_syscall，导致用户 fault 被当作未知 syscall 打印后
       又 eret 回去反复触发，整机死循环。 */
    bl   handle_exception
    /* Phase 9：返回 EL0 前的信号递达点（syscall 返回 / 用户 fault 都经过这里） */
    mov  x0, sp
    bl   signal_deliver
    RESTORE_EL0

common_irq_el0:
    SAVE_EL0
    mov  x0, sp
    mov  x1, #0
    bl   handle_irq
    /* Phase 9：时钟/设备中断把进程从 EL0 打断后，也在这里递达挂起信号
       （kill 的目标可能正忙于用户态循环，靠 IRQ 返回点才能收到） */
    mov  x0, sp
    bl   signal_deliver
    RESTORE_EL0

    /* 供 proc.c 首次切入用户线程：sp 已指向 pt_regs，
       先恢复该线程的浮点现场（thread_create_user/fork 时初始化的 fp_ctx），
       再直接恢复通用寄存器并 eret 到 EL0。 */
.global ret_from_fork
ret_from_fork:
    /* Phase 11：current 改为 per-cpu，调用 smp_current() 取本核任务 */
    bl   smp_current              /* x0 = percpu_current[this_cpu_id()] */
    ldr  x0, [x0, #160]           /* current->fp_ctx（偏移与 proc.h 一致） */
    cbz  x0, 9f                   /* 无 FP 上下文则跳过 */
    ldp  q0,  q1,  [x0, #0]
    ldp  q2,  q3,  [x0, #32]
    ldp  q4,  q5,  [x0, #64]
    ldp  q6,  q7,  [x0, #96]
    ldp  q8,  q9,  [x0, #128]
    ldp  q10, q11, [x0, #160]
    ldp  q12, q13, [x0, #192]
    ldp  q14, q15, [x0, #224]
    ldp  q16, q17, [x0, #256]
    ldp  q18, q19, [x0, #288]
    ldp  q20, q21, [x0, #320]
    ldp  q22, q23, [x0, #352]
    ldp  q24, q25, [x0, #384]
    ldp  q26, q27, [x0, #416]
    ldp  q28, q29, [x0, #448]
    ldp  q30, q31, [x0, #480]
    ldr  x1, [x0, #512]           /* 读回 fpcr（ldp 立即数限 ±504，改用 ldr） */
    ldr  x2, [x0, #520]           /* 读回 fpsr */
    msr  fpcr, x1
    msr  fpsr, x2
9:
    /* Phase 9：调度切入用户任务前也检查一次挂起信号（新任务通常为空，
       但 fork 继承的 pending 可在此刻递达） */
    mov  x0, sp
    bl   signal_deliver
    RESTORE_EL0
