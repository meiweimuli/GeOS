#pragma once
// mm.h — 物理页分配器 + MMU

#define PAGE_SIZE 4096

void mm_init(unsigned long ram_base, unsigned long ram_size);
unsigned long alloc_page(void);          // 返回物理地址，0 表示失败
void free_page(unsigned long paddr);
void mm_dump(void);                      // 打印内存信息

// 建立页表并开启 MMU（identity 映射内核与串口）
void mmu_init(void);
