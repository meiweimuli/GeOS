#pragma once
    /* mm.h — 物理页分配器 + MMU + 用户页表 + 用户内存安全拷贝 */

#define PAGE_SIZE 4096

    /* 用户虚拟地址布局（Phase 6 约定）：
      0x400000 起  = 用户代码/数据（ELF 加载，多页）
      0x410000     = 用户栈（单页，向下生长）
      0x420000 起  = 堆（brk 区，每进程 brk_start/brk 记录） */
#define USER_CODE_BASE  0x400000UL
#define USER_STACK_BASE 0x410000UL
#define USER_HEAP_BASE  0x420000UL

void mm_init(unsigned long ram_base, unsigned long ram_size);
unsigned long alloc_page(void);
void free_page(unsigned long paddr);
void mm_dump(void);
void mmu_init(void);

    /* 用户页表（Phase 5 延续） */
unsigned long *create_user_pgdir(void);
void free_user_pgdir(unsigned long *pg_dir);
void map_page(unsigned long *pg_dir, unsigned long vaddr, unsigned long paddr, unsigned long flags);
#define PTE_USER_RW (1UL<<6)  /* AP=01 EL0可读写 */
#define PTE_USER_RO (3UL<<6)  /* AP=11 EL0只读（演示 COW 可用） */

    /* ---- Phase 6 新增 ---- */

    /* 沿四级页表（L0→L1→L2→L3）逐级下钻，返回 vaddr 映射的物理页（未映射返回 0） */
unsigned long walk_user_pte(unsigned long *pg_dir, unsigned long vaddr);

    /* 安全拷贝：逐页校验用户指针在"当前进程页表"中映射且 EL0 可访问，
      越界/未映射返回 -EFAULT，绝不裸解引用坏指针。dst 为内核缓冲。 */
int copy_from_user(void *dst, const void *usr, unsigned long len);
int copy_to_user(void *usr, const void *src, unsigned long len);

    /* 按 AAPCS64 在用户栈页（0x410000，向下生长）构造初始现场：
      argc/argv[]/NULL/envp[]/NULL/auxv(AT_NULL) + 字符串，
      返回 16 字节对齐的初始 sp；失败返回 0。
      argv/envp 为内核侧字符串指针数组，字符串会被拷入用户栈。 */
unsigned long build_user_stack(unsigned long *pg_dir, const char *argv[], const char *envp[]);

    /* 释放 [start, end) 范围内所有已映射的用户 4KB 页（清 PTE + free_page） */
void free_range_pages(unsigned long *pg_dir, unsigned long start, unsigned long end);

    /* 浮点上下文：q0-q31（每个 128 位 = 2×64 位）+ FPCR + FPSR。
      每线程一页（4KB），挂到 task_struct.fp_ctx（物理地址）。
      布局与 sched.S 中的保存/恢复代码严格对应。 */
struct fp_context {
    unsigned long q[32][2];   /* q0..q31，共 512 字节 */
    unsigned long fpcr;       /* 浮点控制寄存器（舍入模式等） */
    unsigned long fpsr;       /* 浮点状态寄存器（标志位等） */
};
