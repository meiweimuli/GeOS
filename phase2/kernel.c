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

    /* ESR_EC 解码（AArch64 正确值） */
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

void kernel_main(unsigned long dtb_paddr) {
    kprintf("Hello GeOS Phase 2!\n");
    kprintf("DTB paddr = 0x%x\n", dtb_paddr);

    /* 先搬运 DTB 到 2MB 安全区 */
    dtb_paddr = dtb_relocate(dtb_paddr);

    /* 1) 设备树 → 内存发现 */
    unsigned long ram_base = 0, ram_size = 0;
    if (dtb_get_memory(dtb_paddr, &ram_base, &ram_size) != 0) {
        ram_base = 0x40000000UL; ram_size = 128UL << 20;
    }
    kprintf("RAM base=0x%x size=%d MB\n", ram_base, (int)(ram_size >> 20));

    /* 2) 物理页 + MMU + 堆（沿用 Phase 1） */
    mm_init(ram_base, ram_size);
    mmu_init();
    heap_init();
    kprintf("mmu & heap ready\n");

    /* 3) 中断：GIC + 定时器（虚拟定时器 CNTV，PPI 27） */
    gic_init();
    kprintf("GIC ready\n");
    timer_init(200); /* 200ms 周期 */
    irq_enable();
    kprintf("IRQ enabled. Waiting for ticks...\n");

    /* 4) 主循环：忙等，让定时器异步打断 */
    unsigned long loop = 0;
    while (1) {
        loop++;
        if ((loop % 2000000) == 0) kprintf(".");
    }
}