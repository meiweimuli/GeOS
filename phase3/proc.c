    /* proc.c — 极简线程与轮转调度 */
#include "proc.h"
#include "mm.h"
#include "kprintf.h"
#include "irq.h"

#define MAX_TASKS 8

static struct task_struct tasks[MAX_TASKS];
struct task_struct *current = 0;
static int next_tid = 1;

    /* 待回收的退出栈页：thread_exit 切走前记录，由切到的下一位在切换完成后回收，
   避免"仍在运行该栈时 free 当前栈"的 use-after-free */
static unsigned long zombie_stack = 0;

extern void thread_start(void);
void thread_entry_wrapper(void (*fn)(void));

    /* 初始化：把当前执行流设为 tid 0 */
void proc_init(void) {
    for (int i = 0; i < MAX_TASKS; i++) tasks[i].state = 0;
    tasks[0].state = TASK_RUNNING;
    tasks[0].tid = 0;
    current = &tasks[0];
    /* 当前 sp 已是 phase1 的内核栈，无需另分配 */
    __asm__ volatile("mov %0, sp" : "=r"(tasks[0].cpu_context.sp));
}

int thread_create(void (*fn)(void)) {
    int id = -1;
    for (int i = 1; i < MAX_TASKS; i++) if (tasks[i].state == 0) { id = i; break; }
    if (id < 0) return -1;
    unsigned long stack = alloc_page();
    if (!stack) return -1;

    struct task_struct *t = &tasks[id];
    t->tid = next_tid++;
    t->stack = stack;
    t->state = TASK_RUNNABLE;
    /* 栈顶（高地址）向下留 16 字节对齐 */
    unsigned long sp_top = stack + 4096;
    sp_top &= ~15UL;
    t->cpu_context.sp = sp_top;
    t->cpu_context.pc = (unsigned long)thread_start;
    t->cpu_context.x19 = (unsigned long)fn;  /* 传给 thread_start */
    /* 其余寄存器清零 */
    t->cpu_context.x20 = 0; t->cpu_context.x21 = 0; t->cpu_context.x22 = 0;
    t->cpu_context.x23 = 0; t->cpu_context.x24 = 0; t->cpu_context.x25 = 0;
    t->cpu_context.x26 = 0; t->cpu_context.x27 = 0; t->cpu_context.x28 = 0;
    t->cpu_context.fp = 0;
    return t->tid;
}

void thread_entry_wrapper(void (*fn)(void)) {
    fn();
    thread_exit();
}

    /* 回收上一线程退出时遗留的栈页（在切到的新线程上下文调用，旧栈已无人使用） */
void reap_zombie_stack(void) {
    if (zombie_stack) {
        free_page(zombie_stack);
        zombie_stack = 0;
    }
}

void thread_exit(void) {
    /* 记录待回收栈，随即切走；新线程切换完成后 reap_zombie_stack 会回收 */
    current->state = 0;
    zombie_stack = current->stack;
    irq_disable();              /* 防止切换中被 IRQ 重入 schedule */
    schedule();
    while (1) {}
}

    /* 轮转：从 current 下一个开始找 RUNNABLE */
void schedule(void) {
    int cur_idx = current - tasks;
    int next = -1;
    for (int i = 1; i < MAX_TASKS; i++) {
        int idx = (cur_idx + i) % MAX_TASKS;
        if (tasks[idx].state == TASK_RUNNABLE) { next = idx; break; }
    }
    if (next < 0) return;  /* 无可调度 */
    struct task_struct *prev = current;
    struct task_struct *nxt = &tasks[next];
    nxt->state = TASK_RUNNING;
    if (prev->state == TASK_RUNNING) prev->state = TASK_RUNNABLE;
    current = nxt;
    cpu_switch_to(prev, nxt);
    /* 切到新线程后在此返回；回收上一个退出线程的栈（旧栈已无人使用） */
    reap_zombie_stack();
}

void thread_yield(void) {
    irq_disable();
    schedule();
    irq_enable();
}