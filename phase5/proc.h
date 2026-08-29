#pragma once
#include "pt_regs.h"
    /* proc.h — 进程控制块与调度（支持 fork/exec/wait） */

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
    int parent_tid;
    int exit_code;
    unsigned long kstack;
    unsigned long ustack;
    unsigned long *pg_dir;  /* 用户页表（NULL 表示内核线程） */
};

#define TASK_FREE 0
#define TASK_RUNNABLE 1
#define TASK_RUNNING 2
#define TASK_ZOMBIE 3

void proc_init(void);
int thread_create(void (*fn)(void));
int thread_create_user(void (*fn)(void));
int sys_fork(struct pt_regs *regs);
int sys_exec(const char *name);
int sys_wait(int *status);
int sys_exit(int code);
void schedule(void);
void thread_yield(void);
void thread_exit(void);

extern struct task_struct *current;

void cpu_switch_to(struct task_struct *prev, struct task_struct *next);
void thread_start(void);
void ret_from_fork(void);

    /* 由 sched.S 调用：回收上一个退出线程的栈 */
void reap_zombie_stack(void);