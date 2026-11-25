#pragma once
    /* mm.h — 物理页分配器 + MMU + 用户页表 + 用户内存安全拷贝 */

#include <stddef.h>   /* 仅用 NULL（freestanding 也有编译器头） */
struct pt_regs;      /* 缺页服务只需要指针，前向声明即可 */

#define PAGE_SIZE 4096
#define MAX_PHYS_PAGES 32768   /* 最多跟踪 128MB / 4KB 页（与 QEMU virt 默认 RAM 对应） */

    /* 物理页元数据（Phase 10）：每个物理页一个引用计数。
       约定：alloc_page 返回 refcount=1；map_page 不改变计数（映射接管调用者的引用）；
       共享（fork/COW）用 get_page +1；解除映射用 put_page -1，归零才真正归还分配器。 */
struct page {
    int refcount;
};

    /* pfn <-> struct page（pfn 相对 RAM 基址） */
struct page *__pfn_to_page(unsigned long pfn);
unsigned long __page_to_pfn(struct page *p);
unsigned long paddr_to_pfn(unsigned long paddr);
struct page *paddr_to_page(unsigned long paddr);

void get_page(unsigned long paddr);   /* refcount++（共享/新增映射） */
void put_page(unsigned long paddr);   /* refcount--；到 0 才调用 free_page */
int  page_refcount(unsigned long paddr);

    /* 用户虚拟地址布局（Phase 6 约定）：
      0x400000 起  = 用户代码/数据（ELF 加载，多页）
      0x410000     = 用户栈（单页，向下生长）
      0x420000 起  = 堆（brk 区，每进程 brk_start/brk 记录） */
#define USER_CODE_BASE  0x400000UL
#define USER_STACK_BASE 0x410000UL
#define USER_HEAP_BASE  0x420000UL

void mm_init(unsigned long ram_base, unsigned long ram_size);
unsigned long alloc_page(void);       /* 返回 refcount=1 的清零页 */
void free_page(unsigned long paddr);  /* 低层归还：断言 refcount==0 */
void mm_dump(void);
unsigned long mm_free_pages(void);   /* 剩余空闲物理页（演示/统计用） */
void mmu_init(void);

    /* 用户页表（Phase 5 延续） */
unsigned long *create_user_pgdir(void);
void free_user_pgdir(unsigned long *pg_dir);              /* put 数据页 + 释放页表页 */
void free_user_pgdir_tables(unsigned long *pg_dir);       /* 只释放页表页（回滚用） */
void map_page(unsigned long *pg_dir, unsigned long vaddr, unsigned long paddr, unsigned long flags);
#define PTE_USER_RW (1UL<<6)  /* AP=01 EL0可读写 */
#define PTE_USER_RO (3UL<<6)  /* AP=11 EL0只读 */
#define PTE_COW     (1UL<<55) /* Phase 10 软件位：fork 后共享页的写时复制标记 */
    /* 4KB 页描述符的输出地址位是 [47:12]；取物理地址时必须只保留这一段，
       不能用 ~0xFFF（会把 bit55 的 PTE_COW 等高位属性带进物理地址）。 */
#define PTE_ADDR_MASK 0x0000FFFFFFFFF000UL
#define PTE_ADDR(pte) ((pte) & PTE_ADDR_MASK)

    /* ---- Phase 6 新增 ---- */

    /* 沿四级页表（L0→L1→L2→L3）逐级下钻，返回 vaddr 映射的物理页（未映射返回 0） */
unsigned long walk_user_pte(unsigned long *pg_dir, unsigned long vaddr);

    /* 返回 L3 页表项指针（不分配表、不修改）；未映射/非 4KB 页返回 0 */
unsigned long *user_pte_ptr(unsigned long *pg_dir, unsigned long vaddr);

    /* ---- Phase 10：缺页服务 ---- */

    /* 一个"待按需加载"的用户页（ELF 段尚未分配物理页） */
struct pending_page {
    unsigned long vaddr;      /* 页虚拟基址（4KB 对齐） */
    unsigned long file_off;   /* 文件内偏移：该页首字节对应的镜像位置 */
    unsigned int  copy_len;   /* 需要从镜像拷贝的字节数（其余保持 0） */
    unsigned int  dest_off;   /* 拷贝目标在页内的偏移 */
    int           used;       /* 1=已服务（已分配/映射） */
};
#define MAX_PENDING_PAGES 64

    /* 缺页服务统一入口：COW 写缺页 / demand paging。
       write=1 表示写异常（ESR.WnR）。返回 1=已解决（调用方重放指令），0=无法解决。 */
int handle_page_fault(struct pt_regs *regs, unsigned long vaddr, int write);

    /* 把 vaddr 所在 COW 页复制为当前进程私有可写页；0=成功，负=失败 */
int cow_break_page(unsigned long *pg_dir, unsigned long vaddr);

    /* 安全拷贝：逐页校验用户指针在"当前进程页表"中映射且 EL0 可访问，
      越界/未映射返回 -EFAULT，绝不裸解引用坏指针。dst 为内核缓冲。 */
int copy_from_user(void *dst, const void *usr, unsigned long len);
int copy_to_user(void *usr, const void *src, unsigned long len);

    /* 按 AAPCS64 在用户栈页（0x410000，向下生长）构造初始现场：
      argc/argv[]/NULL/envp[]/NULL/auxv(AT_NULL) + 字符串，
      返回 16 字节对齐的初始 sp；失败返回 0。
      argv/envp 为内核侧字符串指针数组，字符串会被拷入用户栈。 */
unsigned long build_user_stack(unsigned long *pg_dir, const char *argv[], const char *envp[]);

    /* 释放 [start, end) 范围内所有已映射的用户 4KB 页（清 PTE + put_page） */
void free_range_pages(unsigned long *pg_dir, unsigned long start, unsigned long end);

    /* 浮点上下文：q0-q31（每个 128 位 = 2×64 位）+ FPCR + FPSR。
      每线程一页（4KB），挂到 task_struct.fp_ctx（物理地址）。
      布局与 sched.S 中的保存/恢复代码严格对应。 */
struct fp_context {
    unsigned long q[32][2];   /* q0..q31，共 512 字节 */
    unsigned long fpcr;       /* 浮点控制寄存器（舍入模式等） */
    unsigned long fpsr;       /* 浮点状态寄存器（标志位等） */
};
