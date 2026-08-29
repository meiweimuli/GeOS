    /* kernel.c — GeOS Phase 1 主程序
 * 演示：DTB 解析 → 物理页分配器 → 开 MMU → 内核堆 */

#include "uart.h"
#include "kprintf.h"
#include "dtb.h"
#include "mm.h"
#include "heap.h"

    /* 异常现场（与 vectors.S 对应） */
struct pt_regs {
    unsigned long x[31];
    unsigned long sp;
    unsigned long pc;
    unsigned long pstate;
};

    /* ESR_EC 解码（AArch64 正确值） */
static const char *decode_ec(unsigned long ec) {
    switch (ec) {
        case 0x00: return "Unknown";
        case 0x01: return "WFI/WFE";
        case 0x07: return "MCR/MRC (CP15)";
        case 0x0E: return "Illegal execution state";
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
    while (1) { /* 永远停在这里，等待人工查看 */ }
}

void kernel_main(unsigned long dtb_paddr) {
    kprintf("Hello GeOS Phase 1!\n");
    kprintf("DTB paddr = 0x%x\n", dtb_paddr);

    /* 先把 DTB 搬到 2MB 安全区，避免后续页分配器把原页清零覆盖 */
    dtb_paddr = dtb_relocate(dtb_paddr);
    kprintf("DTB relocated to 0x%x\n", dtb_paddr);

    /* 1) 解析设备树，获取 RAM 信息 */
    dtb_dump_header(dtb_paddr);
    unsigned long ram_base = 0, ram_size = 0;
    if (dtb_get_memory(dtb_paddr, &ram_base, &ram_size) == 0) {
        kprintf("RAM from DTB: base=0x%x size=0x%x (%d MB)\n",
                ram_base, ram_size, (int)(ram_size >> 20));
    } else {
        /* 兜底：QEMU virt 默认 RAM 128MB @ 0x40000000 */
        ram_base = 0x40000000UL; ram_size = 128UL << 20;
        kprintf("DTB parse failed, fallback RAM base=0x%x size=%d MB\n",
                ram_base, (int)(ram_size >> 20));
    }

    /* 2) 初始化物理页分配器 */
    mm_init(ram_base, ram_size);
    mm_dump();

    /* 简单测试：分配/释放几页 */
    unsigned long p1 = alloc_page();
    unsigned long p2 = alloc_page();
    kprintf("alloc p1=0x%x p2=0x%x\n", p1, p2);
    free_page(p1);
    kprintf("free p1\n"); mm_dump();
    free_page(p2);

    /* 3) 开启 MMU（identity 映射 RAM 与串口） */
    mmu_init();
    kprintf("MMU test: kprintf still works after enable\n");

    /* 4) 内核堆 */
    heap_init();
    char *a = kmalloc(32);
    char *b = kmalloc(100);
    kprintf("kmalloc a=0x%x b=0x%x\n", (unsigned long)a, (unsigned long)b);
    for (int i = 0; i < 10; i++) a[i] = 'A' + i;
    a[10] = '\0';
    kprintf("a = %s\n", a);
    kfree(a);
    char *c = kmalloc(16);
    kprintf("kmalloc c=0x%x (reuse a?)\n", (unsigned long)c);
    heap_dump();

    kprintf("Phase 1 done. System halt.\n");
    while (1) {}
}