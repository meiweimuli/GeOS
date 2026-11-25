    /* spinlock.c — ldxr/stxr 自旋锁与原子操作实现 */
#include "spinlock.h"

unsigned long irq_save(void) {
    unsigned long flags;
    __asm__ volatile("mrs %0, daif" : "=r"(flags) :: "memory");
    __asm__ volatile("msr daifset, #2" ::: "memory");   /* 置 I=1，屏蔽 IRQ */
    return flags;
}

void irq_restore(unsigned long flags) {
    __asm__ volatile("msr daif, %0" :: "r"(flags) : "memory");
}

void spin_lock(spinlock_t *l) {
    unsigned int tmp;
    __asm__ volatile(
        "sevl\n"                       /* 先制造一次 event，避免首个 wfe 永久睡眠 */
        "1: wfe\n"                     /* 等事件（解锁会 sev） */
        "2: ldaxr %w0, [%1]\n"         /* 独占读：Acquire 语义 */
        "cbnz  %w0, 1b\n"              /* 已加锁：回去等 */
        "stxr  %w0, %w2, [%1]\n"       /* 独占写 1 */
        "cbnz  %w0, 2b\n"              /* 写失败（被抢）：重试 */
        : "=&r"(tmp)
        : "r"(&l->locked), "r"(1u)
        : "memory");
    __asm__ volatile("dmb ish" ::: "memory");   /* 获取屏障：锁后的读能看到锁前写 */
}

void spin_unlock(spinlock_t *l) {
    __asm__ volatile("dmb ish" ::: "memory");   /* 释放屏障：锁前写先对其他核可见 */
    __asm__ volatile("stlr %w1, [%0]" :: "r"(&l->locked), "r"(0u) : "memory");
    __asm__ volatile("sev" ::: "memory");       /* 唤醒自旋中的核 */
}

unsigned long atomic_inc(volatile unsigned long *p) {
    unsigned long old, newv;
    unsigned int st;
    __asm__ volatile(
        "1: ldxr %0, [%3]\n"          /* 独占读当前值 */
        "add  %1, %0, #1\n"           /* 新值 = 旧值 + 1 */
        "stxr %w2, %1, [%3]\n"        /* 尝试写回；st=0 成功 */
        "cbnz %w2, 1b\n"              /* 失败（被抢）：重读重试 */
        : "=&r"(old), "=&r"(newv), "=&r"(st)
        : "r"(p)
        : "memory");
    return old;
}

unsigned long atomic_or(volatile unsigned long *p, unsigned long v) {
    unsigned long old, newv;
    unsigned int st;
    __asm__ volatile(
        "1: ldxr %0, [%3]\n"
        "orr  %1, %0, %4\n"
        "stxr %w2, %1, [%3]\n"
        "cbnz %w2, 1b\n"
        : "=&r"(old), "=&r"(newv), "=&r"(st)
        : "r"(p), "r"(v)
        : "memory");
    return old;
}
