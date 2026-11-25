#pragma once
    /* gic.h — GICv2 中断控制器（QEMU virt 用 GICv2） */

void gic_init(void);
void gic_enable_irq(int irq_id);
void gic_init_cpu(void);
void gic_send_sgi(int cpu, int sgi);