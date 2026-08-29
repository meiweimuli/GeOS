#pragma once
    /* gic.h — GICv2 中断控制器（QEMU virt 用 GICv2） */

void gic_init(void);
void gic_enable_irq(int irq_id);