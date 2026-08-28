// proc.c — 极简线程与轮转调度（支持 EL0 用户线程）
#include "proc.h"
#include "mm.h"
#include "pt_regs.h"
#include "kprintf.h"

#define MAX_TASKS 8

static struct task_struct tasks[MAX_TASKS];
struct task_struct *current = 0;
static int next_tid = 1;

extern void thread_start(void);
extern void ret_from_fork(void);
void thread_entry_wrapper(void (*fn)(void));

void proc_init(void) {
    for (int i = 0; i < MAX_TASKS; i++) tasks[i].state = 0;
    tasks[0].state = TASK_RUNNING;
    tasks[0].tid = 0;
    current = &tasks[0];
    __asm__ volatile("mov %0, sp" : "=r"(tasks[0].cpu_context.sp));
}

int thread_create(void (*fn)(void)) {
    int id = -1;
    for (int i = 1; i < MAX_TASKS; i++) if (tasks[i].state == 0) { id = i; break; }
    if (id < 0) return -1;
    unsigned long kstack = alloc_page();
    if (!kstack) return -1;
    struct task_struct *t = &tasks[id];
    t->tid = next_tid++;
    t->kstack = kstack;
    t->ustack = 0;
    t->state = TASK_RUNNABLE;
    unsigned long sp_top = kstack + 4096; sp_top &= ~15UL;
    t->cpu_context.sp = sp_top;
    t->cpu_context.pc = (unsigned long)thread_start;
    t->cpu_context.x19 = (unsigned long)fn;
    t->cpu_context.x20 = t->cpu_context.x21 = t->cpu_context.x22 = 0;
    t->cpu_context.x23 = t->cpu_context.x24 = t->cpu_context.x25 = 0;
    t->cpu_context.x26 = t->cpu_context.x27 = t->cpu_context.x28 = 0;
    t->cpu_context.fp = 0;
    return t->tid;
}

// 用户线程：双栈 + 预置 pt_regs 以便 eret 到 EL0
int thread_create_user(void (*fn)(void)) {
    int id = -1;
    for (int i = 1; i < MAX_TASKS; i++) if (tasks[i].state == 0) { id = i; break; }
    if (id < 0) return -1;
    unsigned long kstack = alloc_page();
    unsigned long ustack = alloc_page();
    if (!kstack || !ustack) return -1;
    struct task_struct *t = &tasks[id];
    t->tid = next_tid++;
    t->kstack = kstack;
    t->ustack = ustack;
    t->state = TASK_RUNNABLE;

    // 在内核栈顶预留 pt_regs，填好 EL0 现场
    struct pt_regs *regs = (struct pt_regs *)(kstack + 4096 - sizeof(struct pt_regs));
    for (int i = 0; i < 31; i++) regs->x[i] = 0;
    regs->sp = ustack + 4096;          // 用户栈顶
    regs->pc = (unsigned long)fn;      // 用户入口
    regs->pstate = 0;                  // EL0t, 开中断
    // cpu_context 指向该 trapframe，pc 指向 ret_from_fork（会 RESTORE+eret）
    t->cpu_context.sp = (unsigned long)regs;
    t->cpu_context.pc = (unsigned long)ret_from_fork;
    t->cpu_context.x19 = t->cpu_context.x20 = t->cpu_context.x21 = 0;
    t->cpu_context.x22 = t->cpu_context.x23 = t->cpu_context.x24 = 0;
    t->cpu_context.x25 = t->cpu_context.x26 = t->cpu_context.x27 = 0;
    t->cpu_context.x28 = t->cpu_context.fp = 0;
    return t->tid;
}

void thread_entry_wrapper(void (*fn)(void)) { fn(); thread_exit(); }

void thread_exit(void) {
    current->state = 0;
    if (current->kstack) free_page(current->kstack);
    if (current->ustack) free_page(current->ustack);
    schedule();
    while (1) {}
}

void schedule(void) {
    int cur_idx = current - tasks;
    int next = -1;
    for (int i = 1; i < MAX_TASKS; i++) {
        int idx = (cur_idx + i) % MAX_TASKS;
        if (tasks[idx].state == TASK_RUNNABLE) { next = idx; break; }
    }
    if (next < 0) return;
    struct task_struct *prev = current;
    struct task_struct *nxt = &tasks[next];
    nxt->state = TASK_RUNNING;
    if (prev->state == TASK_RUNNING) prev->state = TASK_RUNNABLE;
    current = nxt;
    cpu_switch_to(prev, nxt);
}

void thread_yield(void) { schedule(); }
