    /* kernel.c — GeOS Phase 4：EL0 用户态 + svc 系统调用 */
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
#include "syscall.h"

void handle_exception(struct pt_regs *regs, int type) {
    unsigned long esr;
    __asm__ volatile("mrs %0, esr_el1" : "=r"(esr));
    unsigned long ec = (esr >> 26) & 0x3F;
    if (ec == 0x15) {  /* SVC */
        extern void handle_syscall(struct pt_regs *r);
        handle_syscall(regs);
        return;
    }
    unsigned long far;
    __asm__ volatile("mrs %0, far_el1" : "=r"(far));
    kprintf("\n!!! Exception type=%d PC=0x%x ESR=0x%x FAR=0x%x !!!\n", type, regs->pc, esr, far);
    while (1) {}
}

    /* EL0 系统调用封装 */
static long raw_syscall(long n, long a0, long a1, long a2) {
    register long x8 asm("x8") = n;
    register long x0 asm("x0") = a0;
    register long x1 asm("x1") = a1;
    register long x2 asm("x2") = a2;
    asm volatile("svc #0" : "+r"(x0) : "r"(x8), "r"(x1), "r"(x2) : "memory");
    return x0;
}

    /* 两个"用户"程序：本阶段用 EL1 内核线程（thread_create）演示 SVC 机制，
   RAM 保持 EL1 映射，故实际跑在 EL1；真正的 EL0 隔离留待 phase5 */
void user1(void) {
    while (1) {
        long pid = raw_syscall(SYS_GETPID, 0, 0, 0);
        char msg[] = "[U1 pid=1]\n";
        msg[8] = '0' + (char)pid;  /* 简易替换个位 */
        raw_syscall(SYS_WRITE, 1, (long)msg, 10);
        for (volatile long i = 0; i < 800000; i++);
    }
}
void user2(void) {
    while (1) {
        long pid = raw_syscall(SYS_GETPID, 0, 0, 0);
        char msg[] = "[U2 pid=2]\n";
        msg[8] = '0' + (char)pid;
        raw_syscall(SYS_WRITE, 1, (long)msg, 10);
        for (volatile long i = 0; i < 800000; i++);
    }
}

void kernel_main(unsigned long dtb_paddr) {
    kprintf("Hello GeOS Phase 4!\n");
    unsigned long ram_base = 0, ram_size = 0;
    if (dtb_get_memory(dtb_paddr, &ram_base, &ram_size) != 0) {
        ram_base = 0x40000000UL; ram_size = 128UL << 20;
    }
    mm_init(ram_base, ram_size);
    mmu_init();
    heap_init();
    gic_init();
    proc_init();

    thread_create(user1);
    thread_create(user2);
    kprintf("threads created (EL1, via SVC)\n");

    timer_init(100);
    irq_enable();
    kprintf("syscall via SVC on, scheduler on\n");

    /* 主线程变 idle，展示抢占 */
    while (1) {
        /* idle 不做 syscall，仅空转，让用户线程被调度 */
        for (volatile long i = 0; i < 2000000; i++);
    }
}