#pragma once
    /* mm.h — 物理页分配器 + MMU + 用户页表 */

#define PAGE_SIZE 4096

void mm_init(unsigned long ram_base, unsigned long ram_size);
unsigned long alloc_page(void);
void free_page(unsigned long paddr);
void mm_dump(void);
void mmu_init(void);

    /* 用户页表（Phase 5） */
unsigned long *create_user_pgdir(void);
void free_user_pgdir(unsigned long *pg_dir);
void map_page(unsigned long *pg_dir, unsigned long vaddr, unsigned long paddr, unsigned long flags);
#define PTE_USER_RW (1UL<<6)  /* AP=01 EL0可读写 */
#define PTE_USER_RO (3UL<<6)  /* AP=11 EL0只读（演示 COW 可用） */