    /* timer.c — ARM Generic Timer（EL1 虚拟定时器，PPI 27）
   教学要点：定时器是"心跳"，每隔固定时间产生一次 IRQ，驱动调度器 */

#include "timer.h"

unsigned long timer_get_freq(void) {
    unsigned long freq;
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(freq));
    return freq;
}

void timer_init(unsigned int ms) {
    unsigned long freq = timer_get_freq();
    unsigned long tval = freq * ms / 1000;
    /* 使用虚拟定时器 CNTV（PPI 27），在 QEMU EL1 下更可靠 */
    __asm__ volatile("msr cntv_tval_el0, %0" :: "r"(tval));
    __asm__ volatile("msr cntv_ctl_el0, %0" :: "r"(1UL));
    __asm__ volatile("isb");
}

void timer_reload(unsigned int ms) {
    unsigned long freq = timer_get_freq();
    unsigned long tval = freq * ms / 1000;
    __asm__ volatile("msr cntv_tval_el0, %0" :: "r"(tval));
    __asm__ volatile("isb");
}