/* sched.S — 上下文切换与新线程跳板 */

.section .text
.global cpu_switch_to
.global thread_start

/* void cpu_switch_to(prev, next)  x0=prev  x1=next */
/* 仅保存 callee-saved 寄存器（x19-x29, sp, lr），其余由编译器在调用前已保存 */
cpu_switch_to:
    mov  x2, sp
    stp  x19, x20, [x0, #0]
    stp  x21, x22, [x0, #16]
    stp  x23, x24, [x0, #32]
    stp  x25, x26, [x0, #48]
    stp  x27, x28, [x0, #64]
    stp  x29, x2,  [x0, #80]  /* x29(fp) + sp */
    str  x30,      [x0, #96]  /* lr = pc */

    ldp  x19, x20, [x1, #0]
    ldp  x21, x22, [x1, #16]
    ldp  x23, x24, [x1, #32]
    ldp  x25, x26, [x1, #48]
    ldp  x27, x28, [x1, #64]
    ldp  x29, x2,  [x1, #80]
    ldr  x30,      [x1, #96]
    mov  sp, x2
    ret

/* 新线程首次切入时，x19 存线程函数地址 */
/* 此时仍处于 IRQ 屏蔽状态（DAIF.I=1），需手动开中断 */
thread_start:
    bl   reap_zombie_stack       /* 回收上一个退出线程的栈 */
    msr  daifclr, #2
    mov  x0, x19
    bl   thread_entry_wrapper
    b    .