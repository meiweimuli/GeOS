#pragma once
    /* irq.h — CPU 级中断开关与分发 */

struct pt_regs;

void irq_enable(void);  /* 清除 DAIF.I，允许 IRQ */
void irq_disable(void);

    /* 由 vectors.S 的 IRQ 入口调用（带现场与类型） */
void handle_irq(struct pt_regs *regs, int type);