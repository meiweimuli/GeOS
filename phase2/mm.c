    /* mm.c — 物理页分配器 + MMU 页表（教学简洁版） */
    /* 教学要点： */
    /* 1) 物理页：把 RAM 切成 4KB 页，用链表管理空闲页（类似 Linux 的伙伴思想简化版） */
    /* 2) 虚拟内存：ARM64 通过多级页表把虚拟地址翻译成物理地址，MMU 开启后 CPU 看到的都是虚拟地址 */

#include "mm.h"
#include "kprintf.h"

    /* 链接脚本提供的内核结束地址（.bss 之后） */
extern char __bss_end[];
extern char stack_top[];  /* 栈顶也在 .bss 内，end 之后才是空闲内存起点 */

    /* ---- 物理页分配器：最简空闲链表 ---- */
    /* 每个空闲页的前 8 字节存放下一个空闲页的物理地址 */
static unsigned long free_list = 0;  /* 头指针（物理地址，0=空） */
static unsigned long ram_base_g = 0;
static unsigned long ram_size_g = 0;
static unsigned long total_pages = 0;
static unsigned long free_pages = 0;

    /* 把地址向上对齐到 4KB */
static unsigned long align_up(unsigned long v, unsigned long a) {
    return (v + a - 1) & ~(a - 1);
}

void mm_init(unsigned long ram_base, unsigned long ram_size) {
    ram_base_g = ram_base;
    ram_size_g = ram_size;

    unsigned long kernel_end = align_up((unsigned long)__bss_end, PAGE_SIZE);
    unsigned long ram_end = ram_base + ram_size;
    unsigned long first_free = kernel_end;

    /* QEMU 的 DTB 位于 RAM 内（如 0x44000000），但已在 kernel_main 首行
       通过 dtb_relocate 搬到 .bss 的 2MB 安全区，原页可安全回收，故此处
       直接把 [first_free, ram_end) 全部入链，不再跳过 DTB 页 */
    free_list = 0;
    total_pages = 0;
    free_pages = 0;
    for (unsigned long p = first_free; p + PAGE_SIZE <= ram_end; p += PAGE_SIZE) {
        *(unsigned long *)p = free_list;
        free_list = p;
        total_pages++;
        free_pages++;
    }
    kprintf("mm: RAM [0x%x - 0x%x] size=%d MB\n", ram_base, ram_end, (int)(ram_size >> 20));
    kprintf("mm: kernel_end=0x%x free_pages=%d\n", kernel_end, (int)free_pages);
}

unsigned long alloc_page(void) {
    if (!free_list) return 0;
    unsigned long p = free_list;
    free_list = *(unsigned long *)p;
    free_pages--;
    /* 清零（避免旧数据干扰） */
    for (int i = 0; i < PAGE_SIZE / 8; i++) ((unsigned long *)p)[i] = 0;
    return p;
}

void free_page(unsigned long paddr) {
    *(unsigned long *)paddr = free_list;
    free_list = paddr;
    free_pages++;
}

void mm_dump(void) {
    kprintf("mm: total=%d free=%d used=%d\n", (int)total_pages, (int)free_pages, (int)(total_pages - free_pages));
}

    /* ---- MMU：2MB 块映射（最简可用） ---- */
    /* 4KB 粒度下：L0 512GB, L1 每项 1GB, L2 每项 2MB */
    /* 我们只需映射：0x09000000 串口（设备内存）+ 0x40000000 开始的 RAM（普通内存） */

#define DESC_TABLE 0x3UL  /* 下一级表描述符 */
#define DESC_BLOCK 0x1UL  /* 块描述符 */
#define DESC_PAGE  0x3UL  /* 页描述符（L3） */
#define ATTR_AF    (1UL << 10)  /* Accessed */
#define ATTR_SH_INNER (3UL << 8)  /* Inner Shareable */
#define ATTR_AP_RW (0UL << 6)  /* EL1 可读写 */

    /* MAIR 索引：0=Normal(0xFF), 1=Device nGnRE(0x04，允许提前写确认) */
#define ATTR_IDX_NORMAL 0UL
#define ATTR_IDX_DEVICE 1UL

__attribute__((aligned(4096))) static unsigned long pg_l0[512];
__attribute__((aligned(4096))) static unsigned long pg_l1[512];
__attribute__((aligned(4096))) static unsigned long pg_l2_ram[512];
__attribute__((aligned(4096))) static unsigned long pg_l2_dev[512];

void mmu_init(void) {
    /* 1) 清空页表 */
    for (int i = 0; i < 512; i++) pg_l0[i] = 0, pg_l1[i] = 0, pg_l2_ram[i] = 0, pg_l2_dev[i] = 0;

    /* 2) L0[0] -> L1 */
    pg_l0[0] = ((unsigned long)pg_l1) | DESC_TABLE;
    /* 3) L1[0] -> L2_dev（覆盖 0x00000000-0x3fffffff，串口 0x09000000 在其中） */
    /* L1[1] -> L2_ram（覆盖 0x40000000-0x7fffffff，内核 RAM 在其中） */
    pg_l1[0] = ((unsigned long)pg_l2_dev) | DESC_TABLE;
    pg_l1[1] = ((unsigned long)pg_l2_ram) | DESC_TABLE;

    /* 4) L2_dev：只映射串口所在的 2MB 块（0x09000000 属于第 72 个 2MB 块：0x09000000/2M=72） */
    /* 其余块保持 0（未映射，访问会 fault，利于发现越界） */
    /* 设备内存：AttrIdx=1, AP=RW, SH=Inner, AF=1 */
    unsigned long dev_block = (0x09000000UL & ~((2UL<<20)-1));  /* 对齐到 2MB */
    int dev_idx = dev_block >> 21;  /* 2MB 块索引 */
    pg_l2_dev[dev_idx] = dev_block | ATTR_AF | ATTR_SH_INNER | ATTR_AP_RW
                       | (ATTR_IDX_DEVICE << 2) | DESC_BLOCK;
    /* 为方便调试，也把 GIC 所在区域 0x08000000 映射（QEMU virt 的 GIC 基址） */
    unsigned long gic_block = 0x08000000UL;
    pg_l2_dev[gic_block >> 21] = gic_block | ATTR_AF | ATTR_SH_INNER | ATTR_AP_RW
                               | (ATTR_IDX_DEVICE << 2) | DESC_BLOCK;

    /* 5) L2_ram：把 0x40000000 开始的 64 个 2MB 块（共 128MB）映射为普通内存 */
    for (int i = 0; i < 64; i++) {
        unsigned long paddr = 0x40000000UL + (i * (2UL << 20));
        pg_l2_ram[i] = paddr | ATTR_AF | ATTR_SH_INNER | ATTR_AP_RW
                     | (ATTR_IDX_NORMAL << 2) | DESC_BLOCK;
    }

    /* 6) 设置 MAIR：Attr0=0xFF(Normal), Attr1=0x04(Device) */
    __asm__ volatile("msr mair_el1, %0" :: "r"(0x00000000000004FFUL));

    /* 7) 设置 TCR：4KB 粒度，48 位虚拟地址，内外缓存 WriteBack */
    /* IPS=2(40位物理地址), TG1=2(4KB), SH1/0=3, ORGN/IRGN=1, T0SZ/T1SZ=16 */
    unsigned long tcr = (16UL << 0) | (16UL << 16)  /* T0SZ/T1SZ */
                      | (0UL << 14) | (2UL << 30)  /* TG0/TG1 = 4KB */
                      | (3UL << 12) | (3UL << 28)  /* SH0/SH1 Inner */
                      | (1UL << 8)  | (1UL << 24)  /* IRGN0/1 WB */
                      | (1UL << 10) | (1UL << 26)  /* ORGN0/1 WB */
                      | (2UL << 32);  /* IPS=40bit */
    __asm__ volatile("msr tcr_el1, %0" :: "r"(tcr));

    /* 8) 设置页表基址：TTBR0（低半/用户）与 TTBR1（高半/内核）都指向同一张 identity 页表。
   本阶段只用一个地址空间，故双表同值；phase5 起 TTBR0 才会被各进程私有页表切换 */
    __asm__ volatile("msr ttbr0_el1, %0" :: "r"(pg_l0));
    __asm__ volatile("msr ttbr1_el1, %0" :: "r"(pg_l0));
    __asm__ volatile("isb");

    /* 9) 刷新 TLB 与缓存 */
    __asm__ volatile("tlbi vmalle1; dsb sy; isb");

    /* 10) 开 MMU：SCTLR_EL1.M=1, C=1, I=1 */
    unsigned long sctlr;
    __asm__ volatile("mrs %0, sctlr_el1" : "=r"(sctlr));
    sctlr |= (1UL << 0) | (1UL << 2) | (1UL << 12);
    __asm__ volatile("msr sctlr_el1, %0; isb" :: "r"(sctlr));

    kprintf("mmu: enabled (identity map RAM + UART)\n");
}