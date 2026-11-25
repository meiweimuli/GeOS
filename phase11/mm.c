    /* mm.c — 物理页分配器 + MMU 页表（教学简洁版）+ 用户内存安全访问 */
#include "mm.h"
#include "kprintf.h"
#include "proc.h"   /* 供 copy_from_user 校验当前进程页表 */
#include "syscall.h" /* 供 errno 常量（EFAULT 等） */
#include "spinlock.h" /* Phase 11：多核保护页分配器/引用计数 */

extern char __bss_end[];

static unsigned long free_list = 0;
static unsigned long ram_base_g = 0;
static unsigned long ram_size_g = 0;
static unsigned long total_pages = 0;
static unsigned long free_pages = 0;

    /* Phase 10：每个物理页一份元数据（refcount），下标为相对 RAM 基址的 pfn。
       QEMU virt 默认 128MB → 32768 项；数组放 .bss，不占用户内存。 */
static struct page mem_map[MAX_PHYS_PAGES];
static unsigned long pfn_count = 0;
static spinlock_t mm_lock = SPINLOCK_INIT;   /* 保护 free_list / mem_map.refcount */

struct page *__pfn_to_page(unsigned long pfn) {
    if (pfn >= pfn_count) return 0;
    return &mem_map[pfn];
}

unsigned long __page_to_pfn(struct page *p) {
    return (unsigned long)(p - mem_map);
}

unsigned long paddr_to_pfn(unsigned long paddr) {
    if (paddr < ram_base_g) return (unsigned long)-1;
    return (paddr - ram_base_g) / PAGE_SIZE;
}

struct page *paddr_to_page(unsigned long paddr) {
    unsigned long pfn = paddr_to_pfn(paddr);
    if (pfn == (unsigned long)-1) return 0;
    return __pfn_to_page(pfn);
}

    /* 共享页：引用计数 +1（fork/COW 新增一个映射者） */
void get_page(unsigned long paddr) {
    unsigned long flags;
    spin_lock_irqsave(&mm_lock, flags);
    struct page *pg = paddr_to_page(paddr);
    if (pg) pg->refcount++;
    spin_unlock_irqrestore(&mm_lock, flags);
}

    /* 解除一个引用：归零才真正归还分配器（free_page 断言 refcount==0） */
static void free_page_locked(unsigned long paddr) {
    *(unsigned long *)paddr = free_list;
    free_list = paddr;
    free_pages++;
}

void put_page(unsigned long paddr) {
    unsigned long flags;
    spin_lock_irqsave(&mm_lock, flags);
    struct page *pg = paddr_to_page(paddr);
    if (pg) {
        if (pg->refcount <= 0) {             /* 双重释放：只报告，不破坏空闲链 */
            kprintf("mm: BUG put_page refcount=%d paddr=0x%x\n", pg->refcount, (int)paddr);
        } else if (--pg->refcount == 0) {
            free_page_locked(paddr);
        }
    }
    spin_unlock_irqrestore(&mm_lock, flags);
}

int page_refcount(unsigned long paddr) {
    struct page *pg = paddr_to_page(paddr);
    return pg ? pg->refcount : -1;
}

static unsigned long align_up(unsigned long v, unsigned long a) {
    return (v + a - 1) & ~(a - 1);
}

void mm_init(unsigned long ram_base, unsigned long ram_size) {
    ram_base_g = ram_base;
    ram_size_g = ram_size;
    unsigned long kernel_end = align_up((unsigned long)__bss_end, PAGE_SIZE);
    unsigned long ram_end = ram_base + ram_size;

    /* 初始化页元数据：所有 RAM 页 refcount=0（空闲）；超出数组范围的页不跟踪 */
    pfn_count = ram_size / PAGE_SIZE;
    if (pfn_count > MAX_PHYS_PAGES) pfn_count = MAX_PHYS_PAGES;
    for (unsigned long i = 0; i < pfn_count; i++) mem_map[i].refcount = 0;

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
    unsigned long flags;
    spin_lock_irqsave(&mm_lock, flags);
    if (!free_list) { spin_unlock_irqrestore(&mm_lock, flags); return 0; }
    unsigned long p = free_list;
    free_list = *(unsigned long *)p;
    free_pages--;
    struct page *pg = paddr_to_page(p);
    if (pg) pg->refcount = 1;          /* 分配者持有 1 个引用 */
    spin_unlock_irqrestore(&mm_lock, flags);
    for (int i = 0; i < PAGE_SIZE / 8; i++) ((unsigned long *)p)[i] = 0;
    return p;
}

void free_page(unsigned long paddr) {
    unsigned long flags;
    spin_lock_irqsave(&mm_lock, flags);
    struct page *pg = paddr_to_page(paddr);
    if (pg && pg->refcount != 0) {     /* 低层契约：调用前引用计数必须归零 */
        kprintf("mm: BUG free_page refcount=%d paddr=0x%x\n", pg->refcount, (int)paddr);
    } else {
        free_page_locked(paddr);
    }
    spin_unlock_irqrestore(&mm_lock, flags);
}

unsigned long mm_free_pages(void) { return free_pages; }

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

    /* 10) CPACR_EL1.FPEN=11（bit20/21 置 1）：放行 EL0/EL1 使用浮点/SIMD。
       若不配置，用户态执行任何 FP 指令都会触发 Undefined Instruction
       （ESR EC=0x00）trap 进内核，Phase 6 要求 EL0 能真正算浮点。
       内核自身编译带 -mgeneral-regs-only 永不碰 FP，故无需 lazy 方案。 */
    __asm__ volatile("msr cpacr_el1, %0" :: "r"(3UL << 20));
    __asm__ volatile("isb");

    kprintf("mmu: enabled (identity map RAM + UART)\n");
}

    /* ---- 用户页表（Phase 5） ---- */
unsigned long *create_user_pgdir(void) {
    unsigned long *l0 = (unsigned long *)alloc_page();
    if (!l0) return 0;
    for (int i = 0; i < 512; i++) l0[i] = 0;
    unsigned long *l1 = (unsigned long *)alloc_page();
    if (!l1) { put_page((unsigned long)l0); return 0; }
    for (int i = 0; i < 512; i++) l1[i] = 0;
    l0[0] = ((unsigned long)l1) | DESC_TABLE;
    l1[1] = pg_l1[1];  /* 共享内核 RAM（2MB 块，EL1 仅） */
    unsigned long *l2 = (unsigned long *)alloc_page();
    if (!l2) { put_page((unsigned long)l0); put_page((unsigned long)l1); return 0; }
    for (int i = 0; i < 512; i++) l2[i] = 0;
    l1[0] = ((unsigned long)l2) | DESC_TABLE;
    /* 复制设备映射（EL1 仅） */
    l2[0x08000000 >> 21] = pg_l2_dev[0x08000000 >> 21];
    l2[0x09000000 >> 21] = pg_l2_dev[0x09000000 >> 21];
    return l0;
}

    /* 只释放页表页（L3/L2/L1/L0），不碰被映射的数据页。
       用于 COW fork 回滚：数据页的引用已由调用方 put 完毕。 */
void free_user_pgdir_tables(unsigned long *pg_dir) {
    if (!pg_dir) return;
    unsigned long *l1 = (unsigned long *)(pg_dir[0] & ~0xFFFUL);
    if (l1) {
        unsigned long *l2 = (unsigned long *)(l1[0] & ~0xFFFUL);
        if (l2) {
            for (int i = 0; i < 512; i++) {
                if ((l2[i] & 3) == 3)                      /* L3 表描述符 */
                    put_page(l2[i] & ~0xFFFUL);
            }
            put_page((unsigned long)l2);
        }
        put_page((unsigned long)l1);
    }
    put_page((unsigned long)pg_dir);
}

void free_user_pgdir(unsigned long *pg_dir) {
    if (!pg_dir) return;
    unsigned long *l1 = (unsigned long *)(pg_dir[0] & ~0xFFFUL);
    if (l1) {
        unsigned long *l2 = (unsigned long *)(l1[0] & ~0xFFFUL);
        if (l2) {
            /* 逐个 4KB 用户页 put_page：COW 共享页只有在最后一个引用消失时才真正归还 */
            for (int i = 0; i < 512; i++) if (l2[i] & 1) {
                if ((l2[i] & 3) == 3) {
                    unsigned long *l3 = (unsigned long *)(l2[i] & ~0xFFFUL);
                    for (int j = 0; j < 512; j++) if ((l3[j] & 3) == 3)
                        put_page(PTE_ADDR(l3[j]));
                }
            }
        }
    }
    free_user_pgdir_tables(pg_dir);   /* 页表页自身再统一释放 */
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

    /* ---- Phase 6：用户内存安全访问 ---- */

    /* walk_user_pte：沿 pg_dir 逐级下钻四级页表（L0→L1→L2→L3），
      返回 vaddr 所在 4KB 页描述符的物理页基址；任一级未映射/非表描述符返回 0。
      用途：copy_from_user 的范围校验、build_user_stack 定位用户栈物理页。 */
unsigned long walk_user_pte(unsigned long *pg_dir, unsigned long vaddr) {
    /* L0[0] 必须是指向 L1 的表描述符（低 2 位为 0b11），否则说明没有用户空间 */
    unsigned long l0e = pg_dir[0];
    if ((l0e & 3) != 3) return 0;
    unsigned long *l1 = (unsigned long *)(l0e & ~0xFFFUL);
    /* L1[l1i] 指向 L2 表 */
    unsigned long l1e = l1[(vaddr >> 30) & 0x1FF];
    if ((l1e & 3) != 3) return 0;
    unsigned long *l2 = (unsigned long *)(l1e & ~0xFFFUL);
    /* L2[l2i]：若是 L3 表描述符（低 2 位 11）则继续下钻；若是 2MB 块（01）
      说明该地址被内核块映射（EL1 专用），对用户不可用，返回 0 */
    unsigned long l2e = l2[(vaddr >> 21) & 0x1FF];
    if ((l2e & 3) == 3) {
        unsigned long *l3 = (unsigned long *)(l2e & ~0xFFFUL);
        /* L3[l3i] 页描述符（低 2 位 11）才代表一个 4KB 用户页 */
        unsigned long pte = l3[(vaddr >> 12) & 0x1FF];
        if ((pte & 3) == 3) return PTE_ADDR(pte);
    }
    return 0;
}

    /* 返回 L3 页表项指针（只下钻既有表，不分配）；任一级缺失返回 0 */
unsigned long *user_pte_ptr(unsigned long *pg_dir, unsigned long vaddr) {
    if (!pg_dir) return 0;
    unsigned long l0e = pg_dir[0];
    if ((l0e & 3) != 3) return 0;
    unsigned long *l1 = (unsigned long *)(l0e & ~0xFFFUL);
    unsigned long l1e = l1[(vaddr >> 30) & 0x1FF];
    if ((l1e & 3) != 3) return 0;
    unsigned long *l2 = (unsigned long *)(l1e & ~0xFFFUL);
    unsigned long l2e = l2[(vaddr >> 21) & 0x1FF];
    if ((l2e & 3) != 3) return 0;
    unsigned long *l3 = (unsigned long *)(l2e & ~0xFFFUL);
    return &l3[(vaddr >> 12) & 0x1FF];
}

    /* 判断用户地址页是否可安全访问：
      - 必须被当前进程页表映射为 4KB 页；
      - AP 不能是 00（EL0 无访问权）；读允许 AP=01(RW)/11(RO)；
      - 写允许 AP=01；AP=11 且带 PTE_COW 也允许（内核会先 break COW）。 */
static int user_page_accessible(unsigned long *pg_dir, unsigned long vaddr, int write) {
    unsigned long *ptep = user_pte_ptr(pg_dir, vaddr & ~0xFFFUL);
    if (!ptep) return 0;
    unsigned long pte = *ptep;
    if ((pte & 3) != 3) return 0;              /* 该 4KB 页未映射 */
    unsigned long ap = (pte >> 6) & 3;
    if (ap == 0) return 0;                     /* EL0 无访问权 */
    if (write) {
        if (ap != 1 && !(pte & PTE_COW)) return 0;   /* 只读且非 COW：不能写 */
    }
    return 1;
}

    /* 范围校验：len 字节 [addr, addr+len) 覆盖的每一页都必须可访问。 */
static int user_range_ok(unsigned long addr, unsigned long len, int write) {
    if (len == 0) return 1;                 /* 零长度恒安全 */
    if (addr + len < addr) return 0;        /* 指针加法溢出，非法 */
    if (!current || !current->pg_dir) return 0;  /* 内核线程没有用户空间 */
    for (unsigned long a = addr & ~0xFFFUL; a < addr + len; a += PAGE_SIZE)
        if (!user_page_accessible(current->pg_dir, a, write)) return 0;
    return 1;
}

    /* copy_from_user：只读访问，允许 RO 页（字符串字面量/COW 共享页都可读） */
int copy_from_user(void *dst, const void *usr, unsigned long len) {
    if (!user_range_ok((unsigned long)usr, len, 0)) return -EFAULT;
    for (unsigned long i = 0; i < len; i++)
        ((volatile unsigned char *)dst)[i] = ((volatile unsigned char *)usr)[i];
    return 0;
}

    /* copy_to_user：写入前先把范围内的 COW 页 break 成私有可写页，
       否则内核绕过 AP 位直接写物理内存，会写穿到父/子进程共享的页面。 */
int copy_to_user(void *usr, const void *src, unsigned long len) {
    if (!user_range_ok((unsigned long)usr, len, 1)) return -EFAULT;
    for (unsigned long a = (unsigned long)usr & ~0xFFFUL;
         a < (unsigned long)usr + len; a += PAGE_SIZE) {
        unsigned long *ptep = user_pte_ptr(current->pg_dir, a);
        if (ptep && (*ptep & 3) == 3 && (*ptep & PTE_COW)) {
            if (cow_break_page(current->pg_dir, a) != 0) return -EFAULT;
        }
    }
    for (unsigned long i = 0; i < len; i++)
        ((volatile unsigned char *)usr)[i] = ((volatile unsigned char *)src)[i];
    return 0;
}

    /* ---- Phase 10：COW 与 demand paging 的缺页服务 ---- */

static unsigned long cow_faults = 0;
static unsigned long demand_faults = 0;

static void flush_user_tlb(void) {
    __asm__ volatile("tlbi vmalle1; dsb sy; isb");
}

    /* 把 vaddr 所在 COW 页复制成当前进程私有的可写页：
       分配新页 → 拷贝 4KB → 改 PTE 为 RW（清 COW 位）→ put 旧共享页 → 刷 TLB。 */
int cow_break_page(unsigned long *pg_dir, unsigned long vaddr) {
    unsigned long *ptep = user_pte_ptr(pg_dir, vaddr & ~0xFFFUL);
    if (!ptep) return -1;
    unsigned long pte = *ptep;
    if ((pte & 3) != 3 || !(pte & PTE_COW)) return -1;

    unsigned long old = PTE_ADDR(pte);
    unsigned long newp = alloc_page();
    if (!newp) return -2;

    for (int i = 0; i < PAGE_SIZE; i++)
        ((volatile unsigned char *)newp)[i] = ((volatile unsigned char *)old)[i];

    unsigned long keep = pte & 0xFFFUL & ~(3UL << 6);   /* AF/SH/AttrIdx，去掉 AP */
    *ptep = (newp & ~0xFFFUL) | keep | PTE_USER_RW;     /* COW 位随之清除 */
    put_page(old);                                      /* 放弃本进程对旧共享页的引用 */
    flush_user_tlb();
    return 0;
}

    /* 缺页服务统一入口（用户 abort）：
       1) 已有 PTE 且是 COW 写缺页 → 私有复制；
       2) 无 PTE 但存在 pending 记录 → 按需分配+填充；
       3) 其余返回 0，交给 P9 信号/终止路径。 */
int handle_page_fault(struct pt_regs *regs, unsigned long vaddr, int write) {
    (void)regs;
    if (!current || !current->pg_dir) return 0;
    unsigned long pg = vaddr & ~0xFFFUL;

    unsigned long *ptep = user_pte_ptr(current->pg_dir, pg);
    if (ptep && (*ptep & 3) == 3) {
        unsigned long pte = *ptep;
        if (write && (pte & PTE_COW)) {
            int r = cow_break_page(current->pg_dir, pg);
            if (r == 0) {
                cow_faults++;
                kprintf("[pf] COW pid=%d va=0x%x (cow_faults=%d)\n",
                        current->tid, (int)pg, (int)cow_faults);
                return 1;                     /* 已解决：重放写指令 */
            }
        }
        return 0;                             /* 保护性只读/非 COW：无法服务 */
    }

    /* 没有有效 PTE：查 demand paging 的 pending 记录 */
    for (int i = 0; i < current->pending_count; i++) {
        struct pending_page *pp = &current->pending_pages[i];
        if (pp->used || pp->vaddr != pg) continue;

        unsigned long paddr = alloc_page();
        if (!paddr) return 0;
        if (pp->copy_len) {
            if (pp->file_off + pp->copy_len > current->image_len) {
                put_page(paddr);
                return 0;                     /* 记录越界：视为坏程序 */
            }
            for (unsigned int k = 0; k < pp->copy_len; k++)
                ((volatile unsigned char *)paddr)[pp->dest_off + k] =
                    current->image[pp->file_off + k];
        }
        map_page(current->pg_dir, pg, paddr, PTE_USER_RW);
        pp->used = 1;
        flush_user_tlb();
        demand_faults++;
        kprintf("[pf] demand pid=%d va=0x%x (demand_faults=%d)\n",
                current->tid, (int)pg, (int)demand_faults);
        return 1;
    }
    return 0;                                 /* 真正无法解析：交给信号 */
}

    /* 字符串长度（用户程序需要，供 build_user_stack 计算布局） */
static unsigned long user_strlen(const char *s) {
    unsigned long n = 0;
    while (s[n]) n++;
    return n;
}

    /* build_user_stack：按 AAPCS64/Arm ELF ABI 在用户栈页构造初始现场：
      [sp+0]  argc
      [sp+8]  argv[0], argv[1], ..., argv[argc-1]
              argv 结尾 NULL
              envp[0], ..., envp[envc-1], envp 结尾 NULL
              auxv 一个 AT_NULL（8 字节 0）
      字符串本体也从栈顶向下拷入同一页；返回 16 字节对齐的初始 sp。
      这是 ELF 约定：用户 _start 从 sp 读 argc、argv=sp+8。 */
unsigned long build_user_stack(unsigned long *pg_dir, const char *argv[], const char *envp[]) {
    /* 先定位用户栈的物理页（0x410000 必须已在 pg_dir 中映射） */
    unsigned long sp_paddr = walk_user_pte(pg_dir, USER_STACK_BASE);
    if (!sp_paddr) return 0;
    unsigned long top = USER_STACK_BASE + PAGE_SIZE;   /* 0x411000，栈顶 */
    char *base = (char *)sp_paddr;                     /* 物理页映射到内核视角 */

    /* 1) 统计 argc/envc 与全部字符串总长 */
    int argc = 0, envc = 0;
    unsigned long slen = 0;
    while (argv && argv[argc]) { slen += user_strlen(argv[argc]) + 1; argc++; }
    while (envp && envp[envc]) { slen += user_strlen(envp[envc]) + 1; envc++; }

    /* 2) 预留指针数组区大小：argc + argv(N+1) + envp(N+1) + auxv(1) */
    unsigned long nwords = 1 + (argc + 1) + (envc + 1) + 1;
    unsigned long need = slen + nwords * 8;
    if (need > PAGE_SIZE) return 0;   /* 单页放不下，拒绝（教学简化） */

    /* 3) 从栈顶向下写字符串，同时记录每个字符串的起始地址 */
    unsigned long cur = top;
    unsigned long argv_p[16], envp_p[16];   /* 内核栈上的地址暂存（参数少） */
    for (int i = 0; i < argc; i++) {
        unsigned long l = user_strlen(argv[i]);
        cur -= l + 1;                       /* 预留 1 字节 '\0' */
        for (unsigned long k = 0; k < l + 1; k++)
            base[cur - USER_STACK_BASE + k] = argv[i][k];
        argv_p[i] = cur;
    }
    for (int i = 0; i < envc; i++) {
        unsigned long l = user_strlen(envp[i]);
        cur -= l + 1;
        for (unsigned long k = 0; k < l + 1; k++)
            base[cur - USER_STACK_BASE + k] = envp[i][k];
        envp_p[i] = cur;
    }

    /* 4) 字符串区下方写指针数组，从低到高依次是
         argc / argv指针..NULL / envp指针..NULL / auxv AT_NULL */
    unsigned long sp = (cur - nwords * 8) & ~15UL;   /* 16 字节对齐 */
    unsigned long *q = (unsigned long *)&base[sp - USER_STACK_BASE];
    *q++ = (unsigned long)argc;
    for (int i = 0; i < argc; i++) *q++ = argv_p[i];
    *q++ = 0;                              /* argv 数组结尾 NULL */
    for (int i = 0; i < envc; i++) *q++ = envp_p[i];
    *q++ = 0;                              /* envp 数组结尾 NULL */
    *q++ = 0;                              /* auxv: AT_NULL */
    return sp;
}

    /* free_range_pages：释放 [start, end) 范围内所有映射为 4KB 页的用户页：
       逐页定位 L3 表、清 PTE、put_page（共享页只减引用，最后一个引用才归还）。 */
void free_range_pages(unsigned long *pg_dir, unsigned long start, unsigned long end) {
    for (unsigned long v = start; v < end; v += PAGE_SIZE) {
        unsigned long *ptep = user_pte_ptr(pg_dir, v);
        if (!ptep) continue;
        unsigned long pte = *ptep;
        if ((pte & 3) != 3) continue;      /* 未映射，跳过 */
        put_page(PTE_ADDR(pte));           /* 归还/减引用 */
        *ptep = 0;                         /* 清除 PTE */
    }
}