/* kernel.c — GeOS Phase 2 主程序
 * 演示：DTB → 页分配器 → MMU → 堆 → GIC + 定时器中断 */

#include "uart.h"
#include "kprintf.h"
#include "dtb.h"
#include "mm.h"
#include "heap.h"
#include "gic.h"
#include "timer.h"
#include "irq.h"
#include "pt_regs.h"

void handle_exception(struct pt_regs *regs, int type) {
    unsigned long esr, far;
    __asm__ volatile("mrs %0, esr_el1" : "=r"(esr));
    __asm__ volatile("mrs %0, far_el1" : "=r"(far));
    kprintf("\n!!! Exception type=%d PC=0x%x SP=0x%x ESR=0x%x FAR=0x%x !!!\n",
            type, regs->pc, regs->sp, esr, far);
    while (1) {}
}

void kernel_main(unsigned long dtb_paddr) {
    kprintf("Hello GeOS Phase 2!\n");
    kprintf("DTB paddr = 0x%x\n", dtb_paddr);

    // 1) 设备树 → 内存发现
    unsigned long ram_base = 0, ram_size = 0;
    if (dtb_get_memory(dtb_paddr, &ram_base, &ram_size) != 0) {
        ram_base = 0x40000000UL; ram_size = 128UL << 20;
    }
    kprintf("RAM base=0x%x size=%d MB\n", ram_base, (int)(ram_size >> 20));

    // 2) 物理页 + MMU + 堆（沿用 Phase 1）
    mm_init(ram_base, ram_size);
    mmu_init();
    heap_init();
    kprintf("mmu & heap ready\n");

    // 3) 中断：GIC + 定时器
    gic_init();
    kprintf("GIC ready\n");
    timer_init(200); // 200ms 周期
    irq_enable();
    kprintf("IRQ enabled. Waiting for ticks...\n");

    // 4) 主循环：忙等，让定时器异步打断
    unsigned long loop = 0;
    while (1) {
        loop++;
        if ((loop % 2000000) == 0) kprintf(".");
    }
}
