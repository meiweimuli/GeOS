#pragma once
    /* heap.h — 内核堆（kmalloc/kfree），建立在页分配器之上 */

void heap_init(void);
void *kmalloc(unsigned long size);
void kfree(void *ptr);
void heap_dump(void);