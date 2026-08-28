/* kernel.c — GeOS Phase 3 主程序：抢占式多线程 */
#include "uart.h"
#include "kprintf.h"
#include "dtb.h"
#include "mm.h"
#include "heap.h"
#include "gic.h"
#include "timer.h"
#include "irq.h"
#include "pt_regs.h"
#include "proc.h"

void handle_exception(struct pt_regs *regs, int type) {
    unsigned long esr, far;
    __asm__ volatile("mrs %0, esr_el1" : "=r"(esr));
    __asm__ volatile("mrs %0, far_el1" : "=r"(far));
    kprintf("\n!!! Exception type=%d PC=0x%x SP=0x%x ESR=0x%x FAR=0x%x !!!\n",
            type, regs->pc, regs->sp, esr, far);
    while (1) {}
}

void thread1(void) {
    unsigned long n = 0;
    while (1) {
        if ((n++ % 3000000) == 0) kprintf("[T1]");
    }
}
void thread2(void) {
    unsigned long n = 0;
    while (1) {
        if ((n++ % 3000000) == 0) kprintf("[T2]");
    }
}

void kernel_main(unsigned long dtb_paddr) {
    kprintf("Hello GeOS Phase 3!\n");
    unsigned long ram_base = 0, ram_size = 0;
    if (dtb_get_memory(dtb_paddr, &ram_base, &ram_size) != 0) {
        ram_base = 0x40000000UL; ram_size = 128UL << 20;
    }
    mm_init(ram_base, ram_size);
    mmu_init();
    heap_init();
    gic_init();
    proc_init();

    thread_create(thread1);
    thread_create(thread2);
    kprintf("threads created\n");

    timer_init(100); // 100ms 切一次
    irq_enable();
    kprintf("scheduler on\n");

    // 主线程变为 idle
    unsigned long n = 0;
    while (1) {
        if ((n++ % 3000000) == 0) kprintf("[IDLE]");
    }
}
