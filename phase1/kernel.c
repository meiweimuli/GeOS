/* kernel.c — GeOS Phase 1 主程序
 * 演示：DTB 解析 → 物理页分配器 → 开 MMU → 内核堆 */

#include "uart.h"
#include "kprintf.h"
#include "dtb.h"
#include "mm.h"
#include "heap.h"

// 异常现场（与 vectors.S 对应）
struct pt_regs {
    unsigned long x[31];
    unsigned long sp;
    unsigned long pc;
    unsigned long pstate;
};

void handle_exception(struct pt_regs *regs, int type) {
    kprintf("\n!!! Exception type=%d PC=0x%x SP=0x%x !!!\n", type, regs->pc, regs->sp);
    while (1) {}
}

void kernel_main(unsigned long dtb_paddr) {
    kprintf("Hello GeOS Phase 1!\n");
    kprintf("DTB paddr = 0x%x\n", dtb_paddr);

    // 1) 解析设备树，获取 RAM 信息
    dtb_dump_header(dtb_paddr);
    unsigned long ram_base = 0, ram_size = 0;
    if (dtb_get_memory(dtb_paddr, &ram_base, &ram_size) == 0) {
        kprintf("RAM from DTB: base=0x%x size=0x%x (%d MB)\n",
                ram_base, ram_size, (int)(ram_size >> 20));
    } else {
        // 兜底：QEMU virt 默认 RAM 128MB @ 0x40000000
        ram_base = 0x40000000UL; ram_size = 128UL << 20;
        kprintf("DTB parse failed, fallback RAM base=0x%x size=%d MB\n",
                ram_base, (int)(ram_size >> 20));
    }

    // 2) 初始化物理页分配器
    mm_init(ram_base, ram_size);
    mm_dump();

    // 简单测试：分配/释放几页
    unsigned long p1 = alloc_page();
    unsigned long p2 = alloc_page();
    kprintf("alloc p1=0x%x p2=0x%x\n", p1, p2);
    free_page(p1);
    kprintf("free p1\n"); mm_dump();
    free_page(p2);

    // 3) 开启 MMU（identity 映射 RAM 与串口）
    mmu_init();
    kprintf("MMU test: kprintf still works after enable\n");

    // 4) 内核堆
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
