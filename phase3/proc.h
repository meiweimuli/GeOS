#pragma once
    /* proc.h — 线程控制块与调度 */

struct cpu_context {
    unsigned long x19, x20, x21, x22, x23, x24, x25, x26, x27, x28;
    unsigned long fp;  /* x29 */
    unsigned long sp;
    unsigned long pc;
};

struct task_struct {
    struct cpu_context cpu_context;
    int state;  /* 0=free 1=runnable 2=running */
    int tid;
    unsigned long stack;  /* 栈页物理地址 */
};

#define TASK_RUNNABLE 1
#define TASK_RUNNING  2

void proc_init(void);
int thread_create(void (*fn)(void));
void schedule(void);
void thread_yield(void);
void thread_exit(void);

    /* 供 irq 调用 */
extern struct task_struct *current;

    /* 汇编 */
void cpu_switch_to(struct task_struct *prev, struct task_struct *next);
void thread_start(void);

    /* 由 sched.S 调用：回收上一个退出线程的栈 */
void reap_zombie_stack(void);