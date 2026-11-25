    /* user/mini_stdlib.c — 最小 stdlib：malloc 家族 + atoi
      malloc 策略（D5 决策）：基于 brk 的显式空闲链表。
        - 每个块头记录 {数据长度, next, free}；
        - 首次适配（first-fit）找空闲块，够大就分裂（split）；
        - free 后向后合并（coalesce）相邻空闲块，减少碎片；
        - 数据区按 8 字节对齐（块头 24 字节，天然 8 对齐）。
      与内核 heap.c 的空闲链表思路一致，便于对照学习。 */
#include "mini.h"

    /* 块头：size 只算"数据区"（不含本头）；next 串起所有块；free=1 表示可复用。 */
typedef struct block {
    size_t        size;    /* 数据区字节数 */
    struct block *next;    /* 下一块（地址递增） */
    size_t        free;    /* 1=空闲，0=已分配 */
} block_t;

#define HDR_SIZE ((size_t)sizeof(block_t))   /* 块头大小（24 字节） */

static block_t *head;           /* 链表头（按地址递增） */
static unsigned long heap_top;  /* 当前 brk 顶端（0 表示尚未初始化） */

    /* 从 brk 再要 need 字节（至少），在顶端追加一个空闲块并返回它。
       失败返回 0（errno 已由 brk wrapper 设置）。 */
static block_t *grow(size_t need) {
    if (heap_top == 0) {                 /* 首次分配：查询进程当前断点作为堆起点 */
        void *b = brk(0);
        if (b == (void *)-1) return 0;
        heap_top = (unsigned long)b;
    }
    unsigned long want = (heap_top + need + 15) & ~15UL;  /* 向上取 16 字节对齐 */
    void *r = brk((void *)want);         /* 让内核把 [heap_top, want) 映射出来 */
    if (r == (void *)-1) return 0;

    block_t *b = (block_t *)heap_top;    /* 新块正好放在旧顶端处 */
    b->size = (want - heap_top) - HDR_SIZE;
    b->next = 0;
    b->free = 1;

    if (!head) {                         /* 第一条块 */
        head = b;
    } else {                             /* 追加到链表尾部（地址递增） */
        block_t *p = head;
        while (p->next) p = p->next;
        p->next = b;
    }
    heap_top = want;                     /* 更新堆顶 */
    return b;
}

void *malloc(size_t size) {
    if (size == 0) size = 1;             /* malloc(0) 也返回一个唯一可 free 的指针 */
    size = (size + 7) & ~(size_t)7;      /* 数据区 8 字节对齐 */

    for (block_t *b = head; b; b = b->next) {          /* 首次适配 */
        if (!b->free || b->size < size) continue;
        /* 够大且剩余足以再放一个"头+至少 8 字节数据"才分裂，避免碎片化过度 */
        if (b->size >= size + HDR_SIZE + 8) {
            block_t *n = (block_t *)((char *)b + HDR_SIZE + size);
            n->size = b->size - size - HDR_SIZE;
            n->free = 1;
            n->next = b->next;
            b->next = n;
            b->size = size;              /* 前半块缩小为请求大小 */
        }
        b->free = 0;                     /* 标记已分配 */
        return (char *)b + HDR_SIZE;     /* 返回数据区首地址 */
    }

    block_t *nb = grow(HDR_SIZE + size); /* 没有合适空闲块：向 brk 要新内存 */
    if (!nb) return 0;
    nb->free = 0;
    return (char *)nb + HDR_SIZE;
}

void free(void *ptr) {
    if (!ptr) return;                            /* free(NULL) 是合法的空操作 */
    block_t *b = (block_t *)((char *)ptr - HDR_SIZE);  /* 从数据指针退回块头 */
    b->free = 1;

    for (block_t *p = head; p; p = p->next) {    /* 向后合并相邻空闲块 */
        while (p->free && p->next && p->next->free) {
            p->size += HDR_SIZE + p->next->size; /* 吞并下一块 */
            p->next = p->next->next;             /* 跳过被吞并的块头 */
        }
    }
}

void *calloc(size_t nmemb, size_t size) {
    if (size && nmemb > (size_t)-1 / size) {     /* 乘法溢出保护 */
        errno = ENOMEM;
        return 0;
    }
    size_t total = nmemb * size;
    void *p = malloc(total);
    if (!p) return 0;
    memset(p, 0, total);                         /* calloc 语义：清零 */
    return p;
}

void *realloc(void *ptr, size_t size) {
    if (!ptr) return malloc(size);               /* realloc(NULL, n) == malloc(n) */
    if (size == 0) { free(ptr); return 0; }      /* realloc(p, 0) 释放后返回 NULL */

    block_t *b = (block_t *)((char *)ptr - HDR_SIZE);
    size = (size + 7) & ~(size_t)7;
    if (b->size >= size) return ptr;             /* 原块够大：原地复用 */

    void *np = malloc(size);                     /* 不够大：分配新块并拷贝旧数据 */
    if (!np) return 0;
    memcpy(np, ptr, b->size);                    /* 只拷贝旧数据区大小 */
    free(ptr);
    return np;
}

    /* atoi：跳过前导空格，可选正负号，读取连续十进制数字；遇到非数字停止。
       不做溢出检测（教学最小实现）。 */
int atoi(const char *s) {
    int sign = 1, v = 0;
    while (*s == ' ' || *s == '\t' || *s == '\n') s++;
    if (*s == '-') { sign = -1; s++; }
    else if (*s == '+') { s++; }
    while (*s >= '0' && *s <= '9') { v = v * 10 + (*s - '0'); s++; }
    return sign * v;
}
