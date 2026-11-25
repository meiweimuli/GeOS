    /* spinlock.h — 多核自旋锁与原子操作（Phase 11）
      单核靠"关中断"就互斥；多核必须用 ldxr/stxr 的独占访问实现真正的锁。
      分层：spin_lock（纯自旋）+ irq_save/restore（关中断），
      共享结构在可能被中断重入时用 spin_lock_irqsave，避免"持锁被中断、
      中断里再拿同一把锁"的死锁。 */
#pragma once

typedef struct {
    volatile unsigned int locked;   /* 0=空闲，1=已持有 */
} spinlock_t;

#define SPINLOCK_INIT { 0 }

    /* 关中断并返回旧 DAIF（供 irq_restore 精确恢复） */
unsigned long irq_save(void);
void irq_restore(unsigned long flags);

void spin_lock(spinlock_t *l);
void spin_unlock(spinlock_t *l);

    /* 常用组合：先关本核中断再抢锁；解锁后恢复原中断状态。
       嵌套使用时内层保存的 I 位已经是 1，恢复不会提前开中断。 */
#define spin_lock_irqsave(l, flags) do { (flags) = irq_save(); spin_lock(l); } while (0)
#define spin_unlock_irqrestore(l, flags) do { spin_unlock(l); irq_restore(flags); } while (0)

    /* 原子操作：返回旧值（用于统计/共享计数器演示） */
unsigned long atomic_inc(volatile unsigned long *p);
unsigned long atomic_or(volatile unsigned long *p, unsigned long v);
