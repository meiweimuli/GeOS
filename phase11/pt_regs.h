#pragma once
    /* pt_regs.h — 异常现场结构（与 vectors.S 的栈布局一致） */

struct pt_regs {
    unsigned long x[31];  /* x0..x30 */
    unsigned long sp;  /* 进入异常时的 SP */
    unsigned long pc;  /* ELR_EL1 */
    unsigned long pstate;  /* SPSR_EL1 */
};