    /* signal.h — 极简信号机制（Phase 9）
      每个进程维护：pending 位图、mask 位图、每信号 handler 表。
      递达前在用户栈构造 sigframe，handler 返回后经 trampoline 调 sigreturn 恢复现场。 */
#pragma once

#include "pt_regs.h"

struct task_struct;

    /* 信号号（沿用 POSIX 值；位图用 1<<sig，因此 sig < 32） */
#define SIGHUP   1
#define SIGINT   2
#define SIGILL   4
#define SIGFPE   8
#define SIGKILL  9    /* 不可捕获、不可屏蔽 */
#define SIGUSR1  10
#define SIGSEGV  11
#define SIGUSR2  12
#define SIGTERM  15
#define SIGCONT  18   /* 恢复被 SIGSTOP 暂停的进程 */
#define SIGSTOP  19   /* 不可捕获、不可屏蔽 */
#define NSIG     32

    /* 特殊 handler 值（与 POSIX 一致） */
#define SIG_DFL  0UL  /* 默认动作 */
#define SIG_IGN  1UL  /* 忽略 */

    /* sigprocmask 的 how */
#define SIG_BLOCK   0
#define SIG_UNBLOCK 1
#define SIG_SETMASK 2

    /* handler 表项：用户 handler 地址 + 用户态 sigreturn trampoline 地址。
       trampoline 由 libmini 编译进每个用户程序，signal() 时一并传给内核。 */
struct sigaction {
    unsigned long handler;
    unsigned long tramp;
};

    /* 用户栈上的信号帧：保存被中断的完整现场 + 信号号 + 旧 mask + 魔数。
       handler 正常返回后经 trampoline 调 sigreturn，内核从这里恢复。 */
struct sigframe {
    struct pt_regs regs;   /* 被中断时的 34 个寄存器现场（272B） */
    unsigned long signum;  /* 本次递达的信号号 */
    unsigned long mask;    /* 递达前的 mask（sigreturn 时恢复） */
    unsigned long magic;   /* 校验魔数，防止用户伪造/错位 */
};
#define SIGFRAME_MAGIC 0x53494746UL   /* "SIGF" */

    /* task 生命周期中的信号状态管理 */
void signal_task_init(struct task_struct *t);
void signal_task_fork(struct task_struct *child, struct task_struct *parent);
void signal_task_exec(struct task_struct *t);   /* exec 后已捕获的 handler 复位 */

int  signal_valid(int sig);
int  signal_catchable(int sig);
int  signal_raise(struct task_struct *t, int sig);   /* pending |= bit；返回 0/-EINVAL */
void signal_mark_fault(struct task_struct *t, int sig); /* 标记本次为 fault：恢复时跳过故障指令 */

    /* 返回用户态前调用：挑一个 pending&~mask 的信号递达（构造帧或默认动作） */
void signal_deliver(struct pt_regs *regs);

    /* 三个系统调用的实现（syscall.c 负责入表/分发） */
long sys_kill(int pid, int sig);
long sys_signal(int sig, unsigned long handler, unsigned long tramp);
long sys_sigreturn(struct pt_regs *regs);
long sys_sigprocmask(int how, unsigned long mask);
