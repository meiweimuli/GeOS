    /* sched.S — 上下文切换与新线程跳板
      Phase 6：cpu_switch_to 增加浮点现场保存/恢复（q0-q31 + fpcr + fpsr） */

.section .text
.global cpu_switch_to
.global thread_start

    /* task_struct.fp_ctx 字段偏移（与 proc.h 布局一致，proc.c 有编译期校验） */
.equ FP_CTX_OFF, 160

    /* void cpu_switch_to(prev, next)  x0=prev  x1=next
   仅保存 callee-saved 寄存器（x19-x29, sp, lr），其余（x0-x18）由
   AAPCS64 约定在函数调用前后由调用方/被调方各自保存，无需在此处理。
   偏移布局与 struct cpu_context 一一对应：
     x19@0 x20@8 x21@16 x22@24 x23@32 x24@40
     x25@48 x26@56 x27@64 x28@72 fp@80 sp@88 pc@96 */
cpu_switch_to:
    mov  x2, sp                   /* 借 x2 暂存当前 SP（stp 不能直接存 sp） */
    stp  x19, x20, [x0, #0]       /* 保存 x19,x20 → prev.cpu_context@0 */
    stp  x21, x22, [x0, #16]      /* 保存 x21,x22 → @16 */
    stp  x23, x24, [x0, #32]      /* 保存 x23,x24 → @32 */
    stp  x25, x26, [x0, #48]      /* 保存 x25,x26 → @48 */
    stp  x27, x28, [x0, #64]      /* 保存 x27,x28 → @64 */
    stp  x29, x2,  [x0, #80]      /* x29(fp) + sp → @80,@88 */
    str  x30,      [x0, #96]      /* x30(LR)=返回地址 → @96(pc) */

    /* ---- 保存浮点现场（eager，Phase 6 新增）----
       只对用户线程（fp_ctx != 0）保存；内核线程无 FP 页且内核不用 FP，跳过。
       内核编译带 -mgeneral-regs-only，内核代码永不污染浮点寄存器，
       因此切走时的 FP 值就是该用户任务自己的状态。 */
    ldr  x3, [x0, #FP_CTX_OFF]    /* prev->fp_ctx */
    cbz  x3, 2f                   /* 无 FP 上下文则跳过保存 */
    stp  q0,  q1,  [x3, #0]       /* q0,q1 → fp_ctx+0（q 寄存器每个 16 字节） */
    stp  q2,  q3,  [x3, #32]
    stp  q4,  q5,  [x3, #64]
    stp  q6,  q7,  [x3, #96]
    stp  q8,  q9,  [x3, #128]
    stp  q10, q11, [x3, #160]
    stp  q12, q13, [x3, #192]
    stp  q14, q15, [x3, #224]
    stp  q16, q17, [x3, #256]
    stp  q18, q19, [x3, #288]
    stp  q20, q21, [x3, #320]
    stp  q22, q23, [x3, #352]
    stp  q24, q25, [x3, #384]
    stp  q26, q27, [x3, #416]
    stp  q28, q29, [x3, #448]
    stp  q30, q31, [x3, #480]     /* q30,q31 → +480 */
    mrs  x4, fpcr                 /* 读浮点控制寄存器（舍入模式等） */
    mrs  x5, fpsr                 /* 读浮点状态寄存器（标志位等） */
    str  x4, [x3, #512]           /* fpcr→+512（stp/ldp 立即数限 ±504，改用 str） */
    str  x5, [x3, #520]           /* fpsr→+520（与 struct fp_context 一致） */
2:
    /* ---- 恢复浮点现场 ---- */
    ldr  x3, [x1, #FP_CTX_OFF]    /* next->fp_ctx */
    cbz  x3, 3f                   /* 无 FP 上下文（内核线程）则跳过恢复 */
    ldp  q0,  q1,  [x3, #0]
    ldp  q2,  q3,  [x3, #32]
    ldp  q4,  q5,  [x3, #64]
    ldp  q6,  q7,  [x3, #96]
    ldp  q8,  q9,  [x3, #128]
    ldp  q10, q11, [x3, #160]
    ldp  q12, q13, [x3, #192]
    ldp  q14, q15, [x3, #224]
    ldp  q16, q17, [x3, #256]
    ldp  q18, q19, [x3, #288]
    ldp  q20, q21, [x3, #320]
    ldp  q22, q23, [x3, #352]
    ldp  q24, q25, [x3, #384]
    ldp  q26, q27, [x3, #416]
    ldp  q28, q29, [x3, #448]
    ldp  q30, q31, [x3, #480]
    ldr  x4, [x3, #512]           /* 读回 fpcr */
    ldr  x5, [x3, #520]           /* 读回 fpsr */
    msr  fpcr, x4                 /* 写回浮点控制寄存器 */
    msr  fpsr, x5                 /* 写回浮点状态寄存器 */
3:
    ldp  x19, x20, [x1, #0]       /* 恢复 next.cpu_context → x19,x20 */
    ldp  x21, x22, [x1, #16]      /* @16 → x21,x22 */
    ldp  x23, x24, [x1, #32]      /* @32 → x23,x24 */
    ldp  x25, x26, [x1, #48]      /* @48 → x25,x26 */
    ldp  x27, x28, [x1, #64]      /* @64 → x27,x28 */
    ldp  x29, x2,  [x1, #80]      /* @80 → x29, @88 → x2(sp) */
    ldr  x30,      [x1, #96]      /* @96(pc) → x30：跳转目标 */
    mov  sp, x2                   /* 切换内核栈指针到 next 的 SP */
    ret                           /* 跳到 next 上次停下的地址（x30） */

    /* 新线程首次切入：cpu_context.pc 指向这里，x19 存线程函数地址
   此时仍处于 IRQ 屏蔽状态（DAIF.I=1），需手动开中断，否则永远收不到时钟 */
thread_start:
    bl   reap_zombie_stack       /* 回收上一个退出线程的栈 */
    msr  daifclr, #2            /* 清除 DAIF.I（IRQ 屏蔽位），允许中断 */
    mov  x0, x19                /* 线程函数地址 → x0（函数第一个参数） */
    bl   thread_entry_wrapper   /* 调用包装函数 */
    b    .                      /* wrapper 内 thread_exit，不应返回 */
