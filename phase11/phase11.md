# GeOS Phase 11 详解：SMP 多核

> 此前所有 phase 都只有一个核在跑：`boot.S` 用 `mpidr_el1` 判断核号，非 0 核
> `wfe` 死等；同步靠"关中断即原子"。Phase 11 把内核推进到真正的多核：
> **PSCI 唤醒次核、自旋锁/原子操作、per-cpu current 与就绪队列、SGI 核间中断、
> 空核偷任务的负载均衡**，并用"加锁 vs 无锁共享计数器"直观展示数据竞争。
>
> 对应《操作系统》里：SMP 启动（PSCI/spin-table）、`ldxr/stxr` 独占访问、
> 自旋锁与内存屏障、per-CPU 数据、IPI/SGI、每核调度队列与负载均衡。

---

## 0. 与 phase10 的差异

| 维度 | phase10 | phase11（本阶段） | 原因 |
|------|---------|-------------------|------|
| 核数 | 仅 CPU0；其余 `wfe` 死等 | PSCI `CPU_ON` 唤醒次核，每核独立栈/向量/MMU/GIC/定时器 | 真正并行 |
| 同步 | 关中断（单核足够） | `ldxr/stxr` 自旋锁 + 原子操作；共享结构全部上锁 | 多核互斥 |
| `current` | 全局变量 | `percpu_current[NCPU]`，`current` 宏按 `mpidr.Aff0` 取 | 每核独立当前任务 |
| 调度 | 扫描全局 `tasks[]` 轮转 | 每核 `struct rq` 就绪队列 + 全局 `sched_lock`；空核偷任务 | per-cpu 调度 |
| 核间通信 | 无 | GIC SGI 0（重调度）/ SGI 1（唤醒）；`smp_kick_cpu` | 及时性 |
| 页/堆/打印 | 无锁 | `mm_lock` / `heap_lock` / `print_lock` / `uart_lock`（irqsave） | 并发共享 |
| 演示 | COW/demand | 两个共享计数器（加锁/无锁）+ 既有演示回归 | 可视化竞争 |
| 任务上限 | 16 | 24 | 更多用户任务 + 4 个计数 worker |

> **与设计稿的一处偏差（重要）**：design 写的是 DTB **spin-table**，但实际 QEMU virt
> 的 DTB 是 `enable-method="psci"`、`/psci method="hvc"`，**没有** `cpu-release-addr`。
> 因此本 phase 采用 **PSCI CPU_ON（HVC）**：
> `x0=0xC4000003, x1=target cpu(Aff0), x2=entry 物理地址, x3=context`。
> PSCI 返回 0 表示成功；`-smp 2` 时 cpu1 成功、cpu2 返回 `0xfffffffe`（INVALID_PARAMETERS）。
> 这是"按实际平台实现"，原理与 spin-table 相同（唤醒次核到指定入口），阶段文档如实记录。

---

## 1. 文件清单（`diff -rq phase10/ phase11/`，排除构建产物）

新增：
```
spinlock.h
spinlock.c
smp.h
smp.c
```

修改：
```
Makefile
gic.c
gic.h
heap.c
irq.c
kernel.c
kprintf.c
mm.c
proc.c
proc.h
signal.c
uart.c
vectors.S
```

下面每个新增/修改的源文件都有对应讲解代码块。

---

## 2. `spinlock.h/.c`：自旋锁与原子操作

```c
typedef struct {
    volatile unsigned int locked;   /* 0=空闲，1=已持有 */
} spinlock_t;

#define spin_lock_irqsave(l, flags) do { (flags) = irq_save(); spin_lock(l); } while (0)
#define spin_unlock_irqrestore(l, flags) do { spin_unlock(l); irq_restore(flags); } while (0)
```

```c
unsigned long irq_save(void) {
    unsigned long flags;
    __asm__ volatile("mrs %0, daif" : "=r"(flags) :: "memory");
    __asm__ volatile("msr daifset, #2" ::: "memory");   /* I=1 */
    return flags;
}
void irq_restore(unsigned long flags) {
    __asm__ volatile("msr daif, %0" :: "r"(flags) : "memory");
}

void spin_lock(spinlock_t *l) {
    unsigned int tmp;
    __asm__ volatile(
        "sevl\n"                       /* 先制造事件，避免首个 wfe 永久睡眠 */
        "1: wfe\n"
        "2: ldaxr %w0, [%1]\n"         /* 独占读（Acquire） */
        "cbnz  %w0, 1b\n"              /* 已锁：回去等 */
        "stxr  %w0, %w2, [%1]\n"       /* 独占写 1 */
        "cbnz  %w0, 2b\n"              /* 写失败：重试 */
        : "=&r"(tmp) : "r"(&l->locked), "r"(1u) : "memory");
    __asm__ volatile("dmb ish" ::: "memory");
}

void spin_unlock(spinlock_t *l) {
    __asm__ volatile("dmb ish" ::: "memory");
    __asm__ volatile("stlr %w1, [%0]" :: "r"(&l->locked), "r"(0u) : "memory");
    __asm__ volatile("sev" ::: "memory");   /* 唤醒自旋的核 */
}
```

- **为什么需要锁**：关中断只关本核；另一核照样能读写同一结构。
- `ldaxr/stxr` 是独占监视器（exclusive monitor）的配对操作：`stxr` 只有在
  "自 `ldaxr` 后没有其他核改写该地址"时才成功，因此能实现原子的 test-and-set。
- `dmb ish`：释放时把锁前的写对其他核可见；获取时保证锁后的读能看到锁前的写
  （acquire/release 语义）。`sev` 唤醒在 `wfe` 里等锁的核。
- `spin_lock_irqsave`：先存 DAIF 再关中断。嵌套使用时内层保存的 I 位已是 1，
  恢复不会提前开中断——这解决了"持锁被本核中断、中断里再抢同一把锁"的死锁。

```c
unsigned long atomic_inc(volatile unsigned long *p) {
    unsigned long old, newv;
    unsigned int st;
    __asm__ volatile(
        "1: ldxr %0, [%3]\n"          /* 独占读 */
        "add  %1, %0, #1\n"
        "stxr %w2, %1, [%3]\n"        /* 独占写回；st=0 成功 */
        "cbnz %w2, 1b\n"              /* 失败：重读重试 */
        : "=&r"(old), "=&r"(newv), "=&r"(st)
        : "r"(p) : "memory");
    return old;
}
```

- `atomic_inc/atomic_or` 用同样的独占循环；`signal_raise` 用它做跨核 `pending |= bit`。
- 注意操作数必须是 **8 字节对齐**（`ldxr` 的对齐要求）；把 `int` 计数器误传给
  `atomic_inc` 会触发 Alignment Fault（本 phase 实踩）。

---

## 3. `smp.h/.c`：PSCI 唤醒次核

### 3.1 PSCI 调用与 CPU_ON

```c
static long psci_call(long fn, long a1, long a2, long a3) {
    register long x0 asm("x0") = fn;
    register long x1 asm("x1") = a1;
    register long x2 asm("x2") = a2;
    register long x3 asm("x3") = a3;
    __asm__ volatile("hvc #0" : "+r"(x0) : "r"(x1), "r"(x2), "r"(x3) : "memory");
    return x0;                     /* 0=成功，负=PSCI 错误码 */
}

#define PSCI_CPU_ON 0xC4000003L

void smp_boot_secondaries(void) {
    for (int cpu = 1; cpu < NCPU; cpu++) {
        long r = psci_call(PSCI_CPU_ON, cpu /* Aff0 */,
                           (long)(unsigned long)smp_secondary_entry_asm, cpu);
        if (r == 0) online_count++;
        else break;                 /* -smp 1 时 cpu1 就失败，停止探测 */
    }
    kprintf("[smp] online cpus: %d\n", online_count);
    for (int cpu = 1; cpu < online_count; cpu++) gic_send_sgi(cpu, 0);
}
```

- PSCI 调用约定同 SMCCC：功能号 x0、参数 x1-x3；`hvc #0` 陷入 QEMU 的 PSCI 实现。
- `target Aff0` 就是 MPIDR 的 CPU 号（单簇）；`entry` 必须是**物理地址**（次核 MMU 关）。
- `-smp 2` 时 cpu1 成功、cpu2 返回 INVALID_PARAMETERS；循环遇错即停。
- 启动后给每个次核发 SGI 0，让它们立刻进入调度，不必等第一个 100ms tick。

### 3.2 次核入口 trampoline：先设栈，再降 EL

```asm
.section .text
.global smp_secondary_entry_asm
smp_secondary_entry_asm:
    mov  x2, x0                     /* 保存 PSCI context_id */
    mrs  x3, CurrentEL              /* 可能从 EL2 起步 */
    cmp  x3, #0x8
    b.ne 1f
    mov  x3, #(1 << 31)             /* HCR_EL2.RW=1：EL1 使用 AArch64 */
    msr  hcr_el2, x3
    mov  x3, #0x18                  /* 放行 EL1 访问 CNTV */
    msr  cnthctl_el2, x3
    msr  cntvoff_el2, xzr
    adr  x3, 1f
    msr  elr_el2, x3
    mov  x3, #0x5                   /* SPSR：EL1h（SP_EL1） */
    msr  spsr_el2, x3
    eret
1:
    mrs  x0, mpidr_el1
    and  x0, x0, #0xFF              /* cpu = Aff0 */
    lsl  x0, x0, #14                /* cpu * 16KB（栈大小） */
    adrp x1, smp_stacks
    add  x1, x1, :lo12:smp_stacks
    add  x1, x1, x0
    add  sp, x1, #0x4000            /* 栈顶（16B 对齐） */
    mov  x0, x2
    b    smp_secondary_entry
```

- **顺序关键**：PSCI 入口时 `sp` 是未知值，C 函数序言会压栈——所以必须先用汇编
  选本核栈；从 EL2 降 EL1 时，`sp` 在 EL2 是 SP_EL2，eret 到 EL1h 后用的是 SP_EL1，
  因此设 sp 必须在降 EL **之后**。
- 次核 MMU 关闭，代码/数据都用物理地址；`smp_stacks` 在 `.bss`，identity 映射。
- 该 asm 必须放在 `.section .text`：放在数据定义之后会让 asm 落进 `.bss`
  （本 phase 实踩：PSCI 跳到全 0 页面，什么都不打印）。

### 3.3 次核 C 入口：MMU/GIC/定时器/调度

```c
static void secondary_mmu_enable(void) {
    __asm__ volatile("msr mair_el1, %0" :: "r"(0x4FFUL));
    /* TCR 与主核 mmu_init 完全一致（4KB 粒度、48 位 VA、WB、IPS=40bit） */
    __asm__ volatile("msr tcr_el1, %0" :: "r"(tcr_value));
    __asm__ volatile("msr ttbr0_el1, %0" :: "r"((unsigned long)pg_l0));
    __asm__ volatile("msr ttbr1_el1, %0" :: "r"((unsigned long)pg_l0));
    __asm__ volatile("tlbi vmalle1; dsb sy; isb");
    unsigned long sctlr; __asm__ volatile("mrs %0, sctlr_el1" : "=r"(sctlr));
    sctlr |= (1UL << 0) | (1UL << 2) | (1UL << 12);   /* M + C + I */
    __asm__ volatile("msr sctlr_el1, %0; isb" :: "r"(sctlr));
    __asm__ volatile("msr cpacr_el1, %0" :: "r"(3UL << 20));  /* 放行 EL0 FP */
}

void smp_secondary_entry(unsigned long cpu_ctx) {
    int cpu = this_cpu_id();
    __asm__ volatile("mov sp, %0" :: "r"(smp_stack_top(cpu)));
    __asm__ volatile("msr daifset, #2" ::: "memory");   /* 先屏蔽中断 */
    __asm__ volatile("msr vbar_el1, %0; isb" :: "r"((unsigned long)exception_vectors));
    secondary_mmu_enable();

    gic_init_cpu();                 /* 本核 GICC + PPI 使能 */
    gic_enable_irq(27);
    gic_enable_irq(30);
    proc_cpu_online(this_cpu_id());

    timer_init(100);
    irq_enable();
    schedule();                    /* 立刻偷一个任务（不必等 tick） */
    smp_idle_loop();               /* wfe；SGI/timer 唤醒后调度 */
}
```

- 次核必须自己设置 **VBAR_EL1、MMU（同一 pg_l0）、CPACR、GICC、PPI 定时器**；
  这些寄存器/接口都是 per-CPU 的（GICC banked、PPI 使能 banked）。
- 先 `daifset` 屏蔽中断，全部就绪后才 `irq_enable()`，避免"向量表/栈未就绪就进中断"。
- `proc_cpu_online()` 把本核 `percpu_current` 指向 idle 任务（见 §6）。

---

## 4. `gic.c/.h`：SGI 与 per-CPU 接口

```c
#define GICD_SGIR 0xF00

void gic_init_cpu(void) {
    mmio_write(GICC_BASE + GICC_CTLR, 1);   /* banked：每个核自己的 CPU 接口 */
    mmio_write(GICC_BASE + GICC_PMR, 0xFF);
    mmio_write(GICD_BASE + GICD_ISENABLER(0), (1u << 30) | (1u << 27)); /* banked PPI */
}

void gic_send_sgi(int cpu, int sgi) {
    unsigned int val = (unsigned int)(sgi & 0xF);
    val |= (1u << (8 + (cpu & 7)));         /* CPUTarget[7:0] → CPU0..7 */
    mmio_write(GICD_BASE + GICD_SGIR, val); /* TargetListFilter=0：用目标列表 */
}
```

- GICv2 的 `GICC_*` 与 PPI 的 `ISENABLER0` 是 **banked**：主核初始化过不代表次核就绪。
- SGI 号 0-15 预留给核间通信；本项目用 0=重调度、1=唤醒。
- 写 `GICD_SGIR` 即投递；目标核在 IRQ 里按 `IAR & 0xF` 识别。

---

## 5. `irq.c`：SGI 分派

```c
    if (irq_id < 16) {
        *(volatile unsigned int *)(GICC_BASE + GICC_EOIR) = iar;   /* 先确认 */
        if (irq_id == 0 || irq_id == 1) {
            extern void schedule(void);
            schedule();          /* SGI 0/1 都进调度：重调度或从 wfe 醒来 */
        }
        return;
    }
```

- 先写 EOIR 再 schedule：否则切换任务后新任务可能读不到正确 IAR/中断不确认
  （这个坑在 phase3 就记录过）。
- SGI 处理与 timer 共用 `handle_irq`，天然串行；调度器用 `spin_lock_irqsave`
  保护，不会被同核中断重入。

---

## 6. `proc.h/.c`：per-CPU current、就绪队列、偷任务

### 6.1 `current` 改为 per-CPU 宏

```c
extern struct task_struct *percpu_current[NCPU];
#define current (percpu_current[this_cpu_id()])
```

```c
struct task_struct *smp_current(void) {
    int cpu = this_cpu_id();
    if (cpu < 0 || cpu >= NCPU) cpu = 0;
    return percpu_current[cpu];
}
```

- 之前 `current` 是全局符号，`sched.S/vectors.S` 的 `ldr x0,=current` 直接解引用；
  现在 ret_from_fork 改成 `bl smp_current`（见 §7）。
- `this_cpu_id()` 读 `mpidr_el1 & 0xFF`；要求内核数据结构用该核号索引。

### 6.2 每核就绪队列与全局调度锁

```c
struct rq {
    spinlock_t lock;
    struct task_struct *q[MAX_TASKS];
    int len;
};
static struct rq runq[NCPU];
static spinlock_t sched_lock = SPINLOCK_INIT;

static int task_is_idle(struct task_struct *t) { return t && t->tid < 0; }

static void rq_push_locked(int cpu, struct task_struct *t) {
    struct rq *r = &runq[cpu];
    spin_lock(&r->lock);
    if (r->len < MAX_TASKS) { t->state = TASK_RUNNABLE; r->q[r->len++] = t; }
    spin_unlock(&r->lock);
}
static struct task_struct *rq_pop_locked(int cpu) {
    /* FIFO；跳过已退出/被杀但仍留在队列里的任务 */
}
static struct task_struct *steal_locked(int cpu) {
    for (int c = 0; c < NCPU; c++) {
        if (c == cpu) continue;
        struct task_struct *t = rq_pop_locked(c);
        if (t) return t;
    }
    return 0;
}
void sched_enqueue(int cpu, struct task_struct *t) {
    spin_lock_irqsave(&sched_lock, flags);
    rq_push_locked(cpu, t);
    spin_unlock_irqrestore(&sched_lock, flags);
    if (cpu != this_cpu_id()) smp_kick_cpu(cpu);   /* 跨核立即调度 */
}
```

- **锁序**：`sched_lock` → `rq.lock` → 任务内 `mm/heap/kprintf` 锁。全项目遵守，
  避免交叉持锁死锁。
- 任务在"运行中"不占队列；被抢占/主动让出时放回本核队列，空核可偷。
- idle 任务 tid 为负，绝不入队。

### 6.3 `schedule()`：从本核队列取，空了偷

```c
void schedule(void) {
    int cpu = this_cpu_id();
    spin_lock_irqsave(&sched_lock, flags);

    struct task_struct *prev = percpu_current[cpu];
    if (prev && prev->state == TASK_RUNNING && !task_is_idle(prev))
        rq_push_locked(cpu, prev);

    struct task_struct *next = rq_pop_locked(cpu);
    if (!next) next = steal_locked(cpu);          /* 负载均衡 */

    if (!next) {                                   /* 没任务：继续跑或回 idle */
        if (prev && !task_is_idle(prev) && prev->state == TASK_RUNNABLE)
            prev->state = TASK_RUNNING;
        spin_unlock_irqrestore(&sched_lock, flags);
        return;
    }
    if (next == prev) {
        next->state = TASK_RUNNING;
        spin_unlock_irqrestore(&sched_lock, flags);
        return;
    }

    next->state = TASK_RUNNING;
    percpu_current[cpu] = next;
    spin_unlock_irqrestore(&sched_lock, flags);

    if (next->pg_dir) {
        __asm__ volatile("msr ttbr0_el1, %0; isb" :: "r"(next->pg_dir));
        __asm__ volatile("tlbi vmalle1; dsb sy; isb");
    } else {
        __asm__ volatile("msr ttbr0_el1, %0; isb" :: "r"(kernel_pgdir));
        __asm__ volatile("tlbi vmalle1; dsb sy; isb");
    }
    cpu_switch_to(prev, next);    /* prev 可能是 idle 任务，但一定是合法 task_struct */
    reap_pending_zombies();
}
```

- 每个核只看自己的 `runq`；空了才去别的核偷一个（简单负载均衡）。
- 任务"被抢"要防止两个核同时跑同一个：状态 `RUNNABLE → RUNNING` 的转换在
  `sched_lock` 内完成，队列弹出时也校验状态。
- 切换页表、`cpu_switch_to`、延迟回收僵尸都在锁外进行，临界区尽量短。

### 6.4 idle 任务与次核上线

```c
for (int c = 0; c < NCPU; c++) {
    runq[c].len = 0;
    idle_tasks[c].state = TASK_RUNNING;
    idle_tasks[c].tid = -1 - c;
    idle_tasks[c].kstack = smp_stack_top(c);
    idle_tasks[c].cpu_context.sp = smp_stack_top(c);
    idle_tasks[c].cpu_context.pc = (unsigned long)smp_idle_loop;
    percpu_current[c] = (c == 0) ? &tasks[0] : &idle_tasks[c];
}
```

- 主核的 idle 就是 `tasks[0]`（kernel_main 的 wfe 循环）；次核用 `idle_tasks[c]`。
- `cpu_switch_to(prev=idle, next)` 会把 idle 的现场存进 idle_tasks[c]，
  因此 idle 必须是完整的 task_struct（有合法 sp/pc），不能传 NULL。

### 6.5 其它共享状态

- `exit_process`/`sys_wait`/`proc_find` 都持 `sched_lock` 访问 `tasks[]`；
  `queue_zombie_for_reap`/`reap_pending_zombies` 用 `zombieq_lock`。
- `signal_raise` 的 `pending |= bit` 改为 `atomic_or`（跨核 kill 不丢位）。
- fork/exec/thread_create 的入队统一走 `sched_enqueue`；内核线程按 tid 轮转
  分配到 online 核（`tid % smp_cpu_count()`），保证计数器演示跨核并发。

---

## 7. `vectors.S`：ret_from_fork 取本核 current

```asm
ret_from_fork:
    /* Phase 11：current 改为 per-cpu，调用 smp_current() 取本核任务 */
    bl   smp_current              /* x0 = percpu_current[this_cpu_id()] */
    ldr  x0, [x0, #160]           /* current->fp_ctx（偏移与 proc.h 一致） */
    cbz  x0, 9f
    /* ... 恢复 q0-q31 / fpcr / fpsr ... */
9:
    RESTORE_EL0
```

- 原来 `ldr x0, =current` 依赖全局符号；改成函数调用后每个核拿到自己的任务。
- `bl` 会破坏 x0-x18/x30，但随后 `RESTORE_EL0` 从栈上恢复全部寄存器，安全。

---

## 8. 共享结构上锁

### 8.1 页分配器/引用计数（`mm.c`）

```c
static spinlock_t mm_lock = SPINLOCK_INIT;

unsigned long alloc_page(void) {
    spin_lock_irqsave(&mm_lock, flags);
    if (!free_list) { spin_unlock_irqrestore(&mm_lock, flags); return 0; }
    unsigned long p = free_list;
    free_list = *(unsigned long *)p;
    free_pages--;
    struct page *pg = paddr_to_page(p);
    if (pg) pg->refcount = 1;
    spin_unlock_irqrestore(&mm_lock, flags);
    for (int i = 0; i < PAGE_SIZE / 8; i++) ((unsigned long *)p)[i] = 0;  /* 锁外清零 */
    return p;
}

void put_page(unsigned long paddr) {
    spin_lock_irqsave(&mm_lock, flags);
    struct page *pg = paddr_to_page(paddr);
    if (pg && pg->refcount > 0 && --pg->refcount == 0) free_page_locked(paddr);
    spin_unlock_irqrestore(&mm_lock, flags);
}
```

- 页链表与 refcount 必须同一把锁；`put_page → free_page_locked` 用内部函数避免重入。
- 清零放在锁外（页已从空闲链表摘下，其他核不会拿到它）。

### 8.2 内核堆（`heap.c`）

```c
static spinlock_t heap_lock = SPINLOCK_INIT;

void *kmalloc(unsigned long size) {
    spin_lock_irqsave(&heap_lock, flags);
    for (;;) {
        /* 首次适配 + 分裂；找到就解锁返回 */
        if (add_page() == 0) { spin_unlock_irqrestore(&heap_lock, flags); return 0; }
    }
}

void kfree(void *ptr) {
    spin_lock_irqsave(&heap_lock, flags);
    /* 标记空闲 + 向后合并 */
    spin_unlock_irqrestore(&heap_lock, flags);
}
```

- 锁序 `heap → mm`（add_page 里分配页）；全项目没有反向路径。
- 原实现"找不到就递归 kmalloc"在加锁后会自锁；改成 for 循环重试。

### 8.3 串口输出（`kprintf.c` / `uart.c`）

```c
static spinlock_t print_lock = SPINLOCK_INIT;
void kprintf(const char *fmt, ...) {
    spin_lock_irqsave(&print_lock, flags);
    /* ...逐字符 uart_putchar... */
    spin_unlock_irqrestore(&print_lock, flags);
}

static spinlock_t uart_lock = SPINLOCK_INIT;
void uart_putchar(char c) {
    spin_lock_irqsave(&uart_lock, flags);
    while (UART0_FR & (1u << 5)) {}
    UART0_DR = (unsigned int)c;
    spin_unlock_irqrestore(&uart_lock, flags);
}
```

- 两层锁：`print_lock` 串行化整行 `kprintf`；`uart_lock` 保护寄存器写入
  （VFS 的 console write 直接调用 `uart_putchar`，不经过 kprintf）。
- 仍可能出现"两个核各自打一行、字符级交替"吗？`print_lock` 保证整行不交错。

---

## 9. `kernel.c`：启动次核 + 共享计数器演示

### 9.1 启动顺序

```c
    timer_init(100);
    irq_enable();
    smp_boot_secondaries();        /* PSCI 唤醒 cpu1（-smp 2） */

    thread_create(counter_locked_worker);
    thread_create(counter_locked_worker);
    thread_create(counter_unlocked_worker);
    thread_create(counter_unlocked_worker);

    kprintf("SMP ready (cpus=%d)\n", smp_cpu_count());
```

- 先让主核的中断/定时器就绪，再唤醒次核；次核入口会自己初始化本核定时器。
- 计数 worker 是内核线程（EL1），由 `thread_create` 按 tid 轮转分配到 online 核。

### 9.2 加锁 vs 无锁计数器

```c
static spinlock_t counter_lock = SPINLOCK_INIT;
static volatile unsigned long counter_locked, counter_unlocked;

static void counter_locked_worker(void) {
    int cpu = this_cpu_id();
    for (int i = 0; i < COUNTER_ITERS; i++) {
        spin_lock_irqsave(&counter_lock, flags);
        counter_locked++;
        spin_unlock_irqrestore(&counter_lock, flags);
    }
    if (atomic_inc(&locked_done) == 1)
        kprintf("[smp] locked counter=%d (expect %d), last cpu=0x%x\n", ...);
}

static void counter_unlocked_worker(void) {
    atomic_inc(&unlocked_gate);
    while (unlocked_gate < 2) { }     /* 两个 worker 同时开始 */
    for (int i = 0; i < UNLOCKED_ITERS; i++) {
        unsigned long v = counter_unlocked;      /* read */
        for (volatile int d = 0; d < 20; d++) {} /* 放大窗口 */
        counter_unlocked = v + 1;                /* write：覆盖别人的写 */
    }
    ...
}
```

- 加锁版 2×200 万次，结果精确等于 400 万。
- 无锁版故意把 `read` 与 `write` 拉开，两核交错时大量写被覆盖；
  实测约 20 万～40 万（< 40 万期望），直观展示"丢更新"。
- `atomic_inc(&done)` 用于"最后一个完成的 worker 负责打印"，也是原子操作示例。

---

## 10. `Makefile`

```make
OBJS := ... signal.o spinlock.o smp.o user_elf.o kernel.o
```

- 只新增两个内核目标文件；用户侧不变。

---

## 11. 编译与运行

### Windows (PowerShell / CMD)
```powershell
# 在 phase11 目录
make
qemu-system-aarch64 -M virt -cpu cortex-a53 -smp 2 -nographic -kernel kernel.bin
```

### macOS / Linux
```bash
# 在 phase11 目录
make
# 双核（SMP 演示必须）
qemu-system-aarch64 -M virt -cpu cortex-a53 -smp 2 -nographic -kernel kernel.bin &
QPID=$!; sleep 13; kill $QPID

# 单核回归
qemu-system-aarch64 -M virt -cpu cortex-a53 -nographic -kernel kernel.bin
```

调试：
```bash
make qemugdb          # QEMU 停住，GDB stub :1234（-smp 2 时可用 info threads）
```

> 不改 Makefile 也能跑：SMP 是否启用由 QEMU `-smp` 决定；`-smp 1` 时 PSCI 唤醒 cpu1
> 返回错误，内核自动保持单核（日志 `online cpus: 1`）。

---

## 12. 真实 QEMU 输出（`-smp 2`，节选）

```
Hello GeOS Phase 11!
mm: RAM [0x40000000 - 0x48000000] size=128 MB
mm: kernel_end=0x40371000 free_pages=31887
mmu: enabled (identity map RAM + UART)
heap: ready
initramfs: 13 files
...
[smp] PSCI version -> 0x10001
[smp] online cpus: 2
[smp] secondary online (mpidr=0x1)
[smp] locked worker starts on cpu=0x1
[smp] unlocked worker starts on cpu=0x1
hello: argv[1]=from-exec
[handler-sigsegv] resumed after fault, hits=1
!!! User fault PID=6 PC=0x400030 FAR=0x0 EC=0x24 -> signal 11
[smp] locked worker starts on cpu=0x0
[smp] unlocked worker starts on cpu=0x0
[smp] unlocked counter=200487 (expect 400000, 更小=丢更新), last cpu=0x1
[cow-demo] parent after child exit shared_val=111 (expect 111)
[smp] locked counter=4000000 (expect 4000000), last cpu=0x0
```

对照验收：
- `online cpus: 2` + `secondary online (mpidr=0x1)`：次核被 PSCI 唤醒并完成初始化（任务 2.1/2.2）；
- 四个 worker 分别在 `cpu=0x0`/`cpu=0x1` 启动：任务真的跨核并行（任务 2.3/3.1）；
- 加锁计数 = 4,000,000 精确；无锁 = 200,487（丢更新）：锁/原子语义正确（任务 1.1/4.2）；
- `from-exec`、SIGSEGV handler、COW demo 均正常：P8/P9/P10 回归通过（任务 4.3）；
- 单核运行（不加 `-smp`）时 `online cpus: 1`，所有演示照常，行为不退化。

---

## 13. 已知限制

- 调度策略仍是最简单的 FIFO 轮转；没有优先级/CFS、没有周期迁移，负载均衡只在
  "本核队列空"时偷一个。
- 线程创建按 `tid % online` 做静态分配；没有亲和性 API。
- 锁没有死锁检测/调试框架；锁序靠约定与文档。
- 中断控制器固定 GICv2；SGI 只用 0/1 两个号。
- 次核启动用 PSCI（QEMU virt 实际配置），而非设计稿假设的 spin-table；
  两者原理相同，文档已说明差异。
- 未实现 CPU hotplug/CPU_OFF；没有 per-cpu 缓存热数据，`percpu_current` 用数组索引。
