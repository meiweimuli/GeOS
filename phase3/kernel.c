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

static const char *decode_ec(unsigned long ec) {
    switch (ec) {
        case 0x00: return "Unknown";
        case 0x01: return "WFI/WFE";
        case 0x15: return "SVC (AArch64)";
        case 0x24: return "Data Abort (lower EL)";
        case 0x25: return "Data Abort (same EL)";
        case 0x20: return "Instruction Abort (lower EL)";
        case 0x21: return "Instruction Abort (same EL)";
        case 0x2F: return "SError";
        case 0x3C: return "BRK";
        default:   return "Unknown EC";
    }
}

void handle_exception(struct pt_regs *regs, int type) {
    unsigned long esr, far;
    __asm__ volatile("mrs %0, esr_el1" : "=r"(esr));
    __asm__ volatile("mrs %0, far_el1" : "=r"(far));
    unsigned long ec  = (esr >> 26) & 0x3F;
    unsigned long iss = esr & 0x1FFFFFFUL;
    kprintf("\n!!! Kernel Exception !!!\n");
    kprintf("type = %d (vector slot)\n", type);
    kprintf("ESR  = 0x%x  EC=0x%x (%s) ISS=0x%x\n", esr, ec, decode_ec(ec), iss);
    kprintf("FAR  = 0x%x\n", far);
    kprintf("PC   = 0x%x\n", regs->pc);
    kprintf("SP   = 0x%x\n", regs->sp);
    kprintf("PSTATE = 0x%x\n", regs->pstate);
    for (int i = 0; i < 31; i++) {
        kprintf("x%d=0x%x%s", i, regs->x[i], (i % 4 == 3) ? "\n" : " ");
    }
    kprintf("\nSystem halted.\n");
    while (1) { /* 永远停在这里 */ }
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
    /* 先搬运 DTB */
    dtb_paddr = dtb_relocate(dtb_paddr);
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

    timer_init(100); /* 100ms 切一次（虚拟定时器 CNTV） */
    irq_enable();
    kprintf("scheduler on\n");

    /* 主线程变为 idle */
    unsigned long n = 0;
    while (1) {
        if ((n++ % 3000000) == 0) kprintf("[IDLE]");
    }
}