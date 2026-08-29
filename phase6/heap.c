    /* heap.c — 极简内核堆（空闲块链表，首次适配） */
    /* 教学要点：在页分配器之上做"任意大小"分配，类似用户态 malloc 的微缩版 */

#include "heap.h"
#include "mm.h"
#include "kprintf.h"

struct block {
    unsigned long size;  /* 含头部的总大小 */
    struct block *next;
    int free;
};

static struct block *head = 0;

    /* 向页分配器申请一页并切成一个大空闲块；成功返回 1，失败返回 0 */
static int add_page(void) {
    unsigned long p = alloc_page();
    if (!p) { kprintf("heap: out of pages!\n"); return 0; }
    struct block *b = (struct block *)p;
    b->size = 4096;
    b->free = 1;
    b->next = head;
    head = b;
    return 1;
}

void heap_init(void) {
    head = 0;
    add_page();  /* 预先准备一页 */
    kprintf("heap: ready\n");
}

void *kmalloc(unsigned long size) {
    if (size == 0) return 0;
    /* 加上头部并 8 字节对齐 */
    unsigned long need = (size + sizeof(struct block) + 7) & ~7UL;

    struct block *cur = head;
    while (cur) {
        if (cur->free && cur->size >= need) {
            /* 若块过大则分裂 */
            if (cur->size >= need + sizeof(struct block) + 16) {
                struct block *n = (struct block *)((unsigned long)cur + need);
                n->size = cur->size - need;
                n->free = 1;
                n->next = cur->next;
                cur->size = need;
                cur->next = n;
            }
            cur->free = 0;
            return (void *)((unsigned long)cur + sizeof(struct block));
        }
        cur = cur->next;
    }
    /* 没有合适块，再申请一页；若失败（物理页耗尽）则返回 NULL，避免无限递归 */
    if (add_page() == 0) return 0;
    return kmalloc(size);
}

void kfree(void *ptr) {
    if (!ptr) return;
    struct block *b = (struct block *)((unsigned long)ptr - sizeof(struct block));
    b->free = 1;
    /* 简单合并：与下一个连续空闲块合并 */
    if (b->next && b->next->free &&
        (unsigned long)b + b->size == (unsigned long)b->next) {
        b->size += b->next->size;
        b->next = b->next->next;
    }
}

void heap_dump(void) {
    int n = 0;
    for (struct block *b = head; b; b = b->next) n++;
    kprintf("heap: %d blocks\n", n);
}