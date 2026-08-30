    /* mm.c — 物理页分配器 + MMU 页表（教学简洁版） */
#include "mm.h"
#include "kprintf.h"

extern char __bss_end[];

static unsigned long free_list = 0;
static unsigned long ram_base_g = 0;
static unsigned long ram_size_g = 0;
static unsigned long total_pages = 0;
static unsigned long free_pages = 0;

static unsigned long align_up(unsigned long v, unsigned long a) {
    return (v + a - 1) & ~(a - 1);
}

void mm_init(unsigned long ram_base, unsigned long ram_size) {
    ram_base_g = ram_base;
    ram_size_g = ram_size;
    unsigned long kernel_end = align_up((unsigned long)__bss_end, PAGE_SIZE);
    unsigned long ram_end = ram_base + ram_size;
    free_list = 0; total_pages = 0; free_pages = 0;
    for (unsigned long p = kernel_end; p + PAGE_SIZE <= ram_end; p += PAGE_SIZE) {
        *(unsigned long *)p = free_list;
        free_list = p;
        total_pages++; free_pages++;
    }
    kprintf("mm: RAM [0x%x - 0x%x] size=%d MB\n", ram_base, ram_end, (int)(ram_size >> 20));
    kprintf("mm: kernel_end=0x%x free_pages=%d\n", kernel_end, (int)free_pages);
}

unsigned long alloc_page(void) {
    if (!free_list) return 0;
    unsigned long p = free_list;
    free_list = *(unsigned long *)p;
    free_pages--;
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

    /* 页表描述符类型位：低 2 位 01=块、11=表/L3 页（00=无效） */
#define DESC_TABLE 0x3UL
#define DESC_BLOCK 0x1UL
#define ATTR_AF    (1UL << 10)    /* bit10 Accessed：访问过置 1 */
#define ATTR_SH_INNER (3UL << 8)  /* bit8-9 Shareable：Inner Shareable */
#define ATTR_AP_RW_EL1 (0UL << 6) /* bit6-7 AP=00：仅 EL1 可读写 */
#define ATTR_AP_RW_EL0 (1UL << 6) /* AP=01：EL1/EL0 都可读写（用户页） */
#define ATTR_IDX_NORMAL 0UL       /* MAIR 索引 0：Normal 内存 */
#define ATTR_IDX_DEVICE 1UL       /* MAIR 索引 1：Device nGnRE(0x04) */

__attribute__((aligned(4096))) unsigned long pg_l0[512];
__attribute__((aligned(4096))) static unsigned long pg_l1[512];
__attribute__((aligned(4096))) static unsigned long pg_l2_ram[512];
__attribute__((aligned(4096))) static unsigned long pg_l2_dev[512];

void mmu_init(void) {
    /* 1) 清空页表（-mgeneral-regs-only 防 NEON 向量化） */
    for (int i = 0; i < 512; i++) pg_l0[i] = 0, pg_l1[i] = 0, pg_l2_ram[i] = 0, pg_l2_dev[i] = 0;

    /* 2) 表链：L0[0]→L1；L1[0]→L2_dev（0-1G 设备区）；
       L1[1]→L2_ram（1-2G 内核 RAM，0x40000000-0x7fffffff） */
    pg_l0[0] = ((unsigned long)pg_l1) | DESC_TABLE;
    pg_l1[0] = ((unsigned long)pg_l2_dev) | DESC_TABLE;
    pg_l1[1] = ((unsigned long)pg_l2_ram) | DESC_TABLE;

    /* 3) L2_dev：仅映射 UART 0x09000000 所在 2MB 块（0x09000000>>21=72） */
    unsigned long dev_block = (0x09000000UL & ~((2UL<<20)-1));  /* 对齐到 2MB */
    int dev_idx = dev_block >> 21;  /* 2MB 块索引 */
    pg_l2_dev[dev_idx] = dev_block | ATTR_AF | ATTR_SH_INNER | ATTR_AP_RW_EL1
                       | (ATTR_IDX_DEVICE << 2) | DESC_BLOCK;
    /* 顺带映射 GIC 0x08000000（phase2 起中断需要），同属 Device 区 */
    unsigned long gic_block = 0x08000000UL;
    pg_l2_dev[gic_block >> 21] = gic_block | ATTR_AF | ATTR_SH_INNER | ATTR_AP_RW_EL1
                               | (ATTR_IDX_DEVICE << 2) | DESC_BLOCK;

    /* 4) L2_ram：identity 映射 0x40000000 起 64 个 2MB 块（128MB）为 Normal 内存 */
    for (int i = 0; i < 64; i++) {
        unsigned long paddr = 0x40000000UL + (i * (2UL << 20));
        pg_l2_ram[i] = paddr | ATTR_AF | ATTR_SH_INNER | ATTR_AP_RW_EL1
                     | (ATTR_IDX_NORMAL << 2) | DESC_BLOCK;
    }

    /* 5) MAIR：Attr0=0xFF(Normal WBWA)，Attr1=0x04(Device nGnRE) */
    __asm__ volatile("msr mair_el1, %0" :: "r"(0x00000000000004FFUL));

    /* 6) TCR：4KB 粒度；T0SZ/T1SZ=16（虚拟地址 48 位）；TG0/TG1=4KB；
       SH0/SH1=Inner；IRGN/ORGN=WB；IPS=40bit 物理地址 */
    unsigned long tcr = (16UL << 0) | (16UL << 16)
                      | (0UL << 14) | (2UL << 30)
                      | (3UL << 12) | (3UL << 28)
                      | (1UL << 8)  | (1UL << 24)
                      | (1UL << 10) | (1UL << 26)
                      | (2UL << 32);
    __asm__ volatile("msr tcr_el1, %0" :: "r"(tcr));

    /* 7) TTBR0（低半/用户）与 TTBR1（高半/内核）都指向同一张 identity 页表；
       本阶段只用一个地址空间，phase5 起 TTBR0 才被各进程私有页表切换 */
    __asm__ volatile("msr ttbr0_el1, %0" :: "r"(pg_l0));
    __asm__ volatile("msr ttbr1_el1, %0" :: "r"(pg_l0));
    __asm__ volatile("isb");
    /* 8) 刷新 TLB 与缓存，确保新页表生效 */
    __asm__ volatile("tlbi vmalle1; dsb sy; isb");

    /* 9) 开 MMU：SCTLR.M=1(bit0 使能), C=1(bit2 D-Cache), I=1(bit12 I-Cache) */
    unsigned long sctlr;
    __asm__ volatile("mrs %0, sctlr_el1" : "=r"(sctlr));
    sctlr |= (1UL << 0) | (1UL << 2) | (1UL << 12);
    __asm__ volatile("msr sctlr_el1, %0; isb" :: "r"(sctlr));

    kprintf("mmu: enabled (identity map RAM + UART)\n");
}

    /* ---- 用户页表（Phase 5） ---- */
unsigned long *create_user_pgdir(void) {
    unsigned long *l0 = (unsigned long *)alloc_page();
    if (!l0) return 0;
    for (int i = 0; i < 512; i++) l0[i] = 0;
    unsigned long *l1 = (unsigned long *)alloc_page();
    if (!l1) { free_page((unsigned long)l0); return 0; }
    for (int i = 0; i < 512; i++) l1[i] = 0;
    l0[0] = ((unsigned long)l1) | DESC_TABLE;
    l1[1] = pg_l1[1];  /* 共享内核 RAM（2MB 块，EL1 仅） */
    unsigned long *l2 = (unsigned long *)alloc_page();
    if (!l2) { free_page((unsigned long)l0); free_page((unsigned long)l1); return 0; }
    for (int i = 0; i < 512; i++) l2[i] = 0;
    l1[0] = ((unsigned long)l2) | DESC_TABLE;
    /* 复制设备映射（EL1 仅） */
    l2[0x08000000 >> 21] = pg_l2_dev[0x08000000 >> 21];
    l2[0x09000000 >> 21] = pg_l2_dev[0x09000000 >> 21];
    return l0;
}

void free_user_pgdir(unsigned long *pg_dir) {
    if (!pg_dir) return;
    unsigned long *l1 = (unsigned long *)(pg_dir[0] & ~0xFFFUL);
    if (l1) {
        unsigned long *l2 = (unsigned long *)(l1[0] & ~0xFFFUL);
        if (l2) {
            /* 释放 L2 下的 L3 表及其中 4KB 数据页（用户代码/栈） */
            for (int i = 0; i < 512; i++) if (l2[i] & 1) {
                if ((l2[i] & 3) == 3) {
                    unsigned long *l3 = (unsigned long *)(l2[i] & ~0xFFFUL);
                    for (int j = 0; j < 512; j++) if (l3[j] & 1) {
                        unsigned long paddr = l3[j] & ~0xFFFUL;
                        /* 4KB 页（最低两位 11）才需释放，块描述符不处理 */
                        if ((l3[j] & 3) == 3) free_page(paddr);
                    }
                    free_page((unsigned long)l3);
                }
            }
            free_page((unsigned long)l2);
        }
        free_page((unsigned long)l1);
    }
    free_page((unsigned long)pg_dir);
}

void map_page(unsigned long *pg_dir, unsigned long vaddr, unsigned long paddr, unsigned long flags) {
    int l1i = (vaddr >> 30) & 0x1FF;
    int l2i = (vaddr >> 21) & 0x1FF;
    int l3i = (vaddr >> 12) & 0x1FF;
    unsigned long *l1 = (unsigned long *)(pg_dir[0] & ~0xFFFUL);
    unsigned long *l2 = (unsigned long *)(l1[l1i] & ~0xFFFUL);
    unsigned long *l3 = (unsigned long *)(l2[l2i] & ~0xFFFUL);
    if (!(l2[l2i] & 3)) {  /* 未映射，分配 L3 */
        l3 = (unsigned long *)alloc_page();
        for (int i = 0; i < 512; i++) l3[i] = 0;
        l2[l2i] = ((unsigned long)l3) | DESC_TABLE;
    } else if ((l2[l2i] & 3) == 1) {
        /* 已是 2MB 块描述符（设备映射），无法叠加 4KB 页，放弃本次映射（教学简化） */
        return;
    } else {
        l3 = (unsigned long *)(l2[l2i] & ~0xFFFUL);
    }
    /* 4KB 页描述符：AF + SH + AP + AttrIdx + 0x3 */
    l3[l3i] = (paddr & ~0xFFFUL) | (1UL << 10) | (3UL << 8) | flags | (ATTR_IDX_NORMAL << 2) | 0x3;
}