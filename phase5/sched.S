    /* sched.S — 上下文切换与新线程跳板 */

.section .text
.global cpu_switch_to
.global thread_start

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