#pragma once
    /* proc.h — 线程控制块与调度（支持内核线程与用户线程） */

struct cpu_context {
    unsigned long x19, x20, x21, x22, x23, x24, x25, x26, x27, x28;
    unsigned long fp;
    unsigned long sp;
    unsigned long pc;
};

struct task_struct {
    struct cpu_context cpu_context;
    int state;
    int tid;
    unsigned long kstack;  /* 内核栈 */
    unsigned long ustack;  /* 用户栈（仅用户线程） */
};

#define TASK_RUNNABLE 1
#define TASK_RUNNING  2

void proc_init(void);
int thread_create(void (*fn)(void));  /* 内核线程 */
int thread_create_user(void (*fn)(void));  /* 用户线程（EL0） */
void schedule(void);
void thread_yield(void);
void thread_exit(void);

extern struct task_struct *current;

void cpu_switch_to(struct task_struct *prev, struct task_struct *next);
void thread_start(void);
void ret_from_fork(void);

    /* 由 sched.S 调用：回收上一个退出线程的栈 */
void reap_zombie_stack(void);