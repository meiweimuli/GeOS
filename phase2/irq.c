    /* irq.c — 中断分发（衔接 GIC 与定时器） */

#include "kprintf.h"
#include "timer.h"
#include "pt_regs.h"

#define GICC_BASE 0x08010000UL
#define GICC_IAR  0x0C
#define GICC_EOIR 0x10

static volatile unsigned long tick = 0;

void irq_enable(void) {
    __asm__ volatile("msr daifclr, #2" ::: "memory");  /* 清 I 位 */
}
void irq_disable(void) {
    __asm__ volatile("msr daifset, #2" ::: "memory");
}

    /* 被 vectors.S 的 IRQ 入口调用（此时已保存现场，regs/type 可用于调试） */
void handle_irq(struct pt_regs *regs, int type) {
    (void)regs; (void)type;
    unsigned int iar = *(volatile unsigned int *)(GICC_BASE + GICC_IAR);
    unsigned int irq_id = iar & 0x3FF;  /* 低 10 位是中断号 */

    if (irq_id == 27 || irq_id == 30) {  /* 虚拟 CNTV(27) 或物理 CNTP(30) */
        tick++;
        kprintf("[Tick %d] ", (int)tick);
        timer_reload(200);  /* 200ms 周期 */
    } else if (irq_id != 1023) {  /* 1023 = 伪中断（无待处理） */
        kprintf("[IRQ %d] ", irq_id);
    }

    /* 写 EOIR 通知 GIC 中断处理完成 */
    *(volatile unsigned int *)(GICC_BASE + GICC_EOIR) = iar;
}