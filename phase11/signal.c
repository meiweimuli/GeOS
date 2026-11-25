    /* signal.c — 信号状态、系统调用与用户态递达（Phase 9）
      核心：递达点只在"返回 EL0 前"；把现场压到用户栈，eret 进 handler；
      handler 返回 → libmini trampoline 发 sigreturn → 内核恢复现场。 */
#include "signal.h"
#include "proc.h"
#include "syscall.h"
#include "mm.h"
#include "kprintf.h"
#include "spinlock.h"

static unsigned long sigbit(int sig) { return 1UL << (unsigned)sig; }

    /* 逐字复制 pt_regs：内核 freestanding 没有 memcpy，而结构体赋值会被
       GCC 降级成 memcpy 调用，因此这里显式按 unsigned long 拷贝。 */
static void copy_ptregs(struct pt_regs *dst, const struct pt_regs *src) {
    unsigned long *d = (unsigned long *)dst;
    const unsigned long *s = (const unsigned long *)src;
    for (unsigned long i = 0; i < sizeof(struct pt_regs) / sizeof(unsigned long); i++)
        d[i] = s[i];
}

int signal_valid(int sig) { return sig > 0 && sig < NSIG; }

    /* SIGKILL/SIGSTOP 永远不可捕获（也不能被 mask 挡住） */
int signal_catchable(int sig) { return sig != SIGKILL && sig != SIGSTOP; }

    /* 默认动作：0=ignore, 1=terminate, 2=stop */
static int default_action(int sig) {
    switch (sig) {
    case SIGKILL: return 1;
    case SIGSTOP: return 2;
    case SIGCONT: return 0;               /* 仅用于唤醒，不终止 */
    default:      return 1;               /* SEGV/ILL/FPE/INT/TERM/USR* 默认终止 */
    }
}

void signal_task_init(struct task_struct *t) {
    t->pending = 0;
    t->mask = 0;
    t->sig_skip = 0;
    for (int i = 0; i < NSIG; i++) {
        t->sigact[i].handler = SIG_DFL;
        t->sigact[i].tramp = 0;
    }
}

void signal_task_fork(struct task_struct *child, struct task_struct *parent) {
    child->pending = parent->pending;     /* 挂起信号随 fork 复制（教学简化） */
    child->mask = parent->mask;
    child->sig_skip = 0;
    for (int i = 0; i < NSIG; i++) child->sigact[i] = parent->sigact[i];
}

void signal_task_exec(struct task_struct *t) {
    /* exec 后已捕获的 handler 复位为默认（POSIX 语义）；mask 与 pending 保留 */
    for (int i = 0; i < NSIG; i++) {
        t->sigact[i].handler = SIG_DFL;
        t->sigact[i].tramp = 0;
    }
    t->sig_skip = 0;
}

int signal_raise(struct task_struct *t, int sig) {
    if (!t || !signal_valid(sig)) return -EINVAL;
    /* 跨核 kill：pending 用原子 OR，避免两个核同时发信号丢位 */
    atomic_or(&t->pending, sigbit(sig));

    /* SIGKILL/SIGCONT 要能把 stopped 进程唤醒，否则它永远没机会处理 */
    if ((sig == SIGKILL || sig == SIGCONT) && t->state == TASK_STOPPED)
        t->state = TASK_RUNNABLE;
    return 0;
}

void signal_mark_fault(struct task_struct *t, int sig) {
    if (signal_valid(sig)) t->sig_skip |= sigbit(sig);
}

    /* ---------- 系统调用 ---------- */

long sys_kill(int pid, int sig) {
    if (!signal_valid(sig)) return -EINVAL;
    struct task_struct *t = proc_find(pid);
    if (!t) return -ESRCH;
    return signal_raise(t, sig);
}

long sys_signal(int sig, unsigned long handler, unsigned long tramp) {
    if (!signal_valid(sig)) return -EINVAL;
    if (!signal_catchable(sig)) return -EINVAL;      /* SIGKILL/SIGSTOP 拒绝安装 */
    if (handler != SIG_DFL && handler != SIG_IGN && tramp == 0) return -EINVAL;

    unsigned long old = current->sigact[sig].handler;
    current->sigact[sig].handler = handler;
    current->sigact[sig].tramp = tramp;
    if (handler == SIG_IGN) current->pending &= ~sigbit(sig);  /* 忽略：清挂起 */
    return (long)old;
}

long sys_sigprocmask(int how, unsigned long mask) {
    /* SIGKILL/SIGSTOP 不可屏蔽：无论用户传什么，这两位始终为 0 */
    mask &= ~(sigbit(SIGKILL) | sigbit(SIGSTOP));

    unsigned long old = current->mask;
    if (how == SIG_BLOCK)        current->mask |= mask;
    else if (how == SIG_UNBLOCK) current->mask &= ~mask;
    else if (how == SIG_SETMASK) current->mask = mask;
    else return -EINVAL;
    return (long)old;                                 /* 返回旧 mask，方便用户保存 */
}

    /* sigreturn：handler 经 trampoline 调进来，regs->sp 指向信号帧。
       校验魔数 → 恢复完整现场 + 旧 mask；返回值随后被分发器写回 x0。 */
long sys_sigreturn(struct pt_regs *regs) {
    struct sigframe kf;
    if (copy_from_user(&kf, (void *)regs->sp, sizeof(kf)) < 0) return -EFAULT;
    if (kf.magic != SIGFRAME_MAGIC) return -EFAULT;

    current->mask = kf.mask;                /* 恢复递达前的屏蔽字 */
    unsigned long x0 = kf.regs.x[0];        /* 恢复后的 x0（分发器会写回） */
    copy_ptregs(regs, &kf.regs);
    return (long)x0;
}

    /* ---------- 递达 ---------- */

    /* 在用户栈构造 sigframe 并改写 trapframe 进入 handler。
       失败（栈不可写/对齐异常）则按 SIGSEGV 终止进程，避免内核死循环。 */
static void deliver_frame(struct pt_regs *regs, int sig, unsigned long handler,
                          unsigned long tramp, int skip_instruction) {
    struct sigframe kf;
    copy_ptregs(&kf.regs, regs);            /* 保存被中断的完整现场 */
    kf.signum = (unsigned long)sig;
    kf.mask = current->mask;               /* 旧 mask：sigreturn 时恢复 */
    kf.magic = SIGFRAME_MAGIC;
    if (skip_instruction) kf.regs.pc += 4; /* fault 恢复：跳过触发故障的那条指令 */

    unsigned long frame = (regs->sp - sizeof(kf)) & ~15UL;  /* 帧底，16B 对齐 */
    if (copy_to_user((void *)frame, &kf, sizeof(kf)) < 0) {
        proc_terminate_with_signal(regs, SIGSEGV);          /* 栈不可写：无法安全恢复 */
        return;
    }

    current->mask |= sigbit(sig);          /* handler 期间自动屏蔽自身 */
    regs->sp = frame;                      /* handler 栈顶 = 帧底（向下生长不覆盖帧） */
    regs->pc = handler;                    /* eret 进入用户 handler */
    regs->pstate = 0;                      /* EL0t */
    regs->x[0] = (unsigned long)sig;       /* handler(signum) 的第一个参数 */
    regs->x[30] = tramp;                   /* handler 返回 → trampoline → sigreturn */
}

void signal_deliver(struct pt_regs *regs) {
    struct task_struct *t = current;
    if (!t) return;

    for (int sig = 1; sig < NSIG; sig++) {
        unsigned long bit = sigbit(sig);
        if (!(t->pending & bit)) continue;

        /* SIGKILL/SIGSTOP 不可屏蔽；其余被 mask 的保持 pending */
        if ((t->mask & bit) && sig != SIGKILL && sig != SIGSTOP) continue;

        t->pending &= ~bit;

        unsigned long h = t->sigact[sig].handler;
        if (h != SIG_DFL && h != SIG_IGN) {           /* 用户 handler */
            int skip = (t->sig_skip & bit) != 0;
            t->sig_skip &= ~bit;
            deliver_frame(regs, sig, h, t->sigact[sig].tramp, skip);
            return;
        }
        if (h == SIG_IGN) continue;                    /* 显式忽略 */

        int act = default_action(sig);
        if (act == 1) {                                /* terminate */
            proc_terminate_with_signal(regs, sig);
            return;
        }
        if (act == 2) {                                /* SIGSTOP：暂停直到 SIGCONT */
            t->state = TASK_STOPPED;
            while (t->state == TASK_STOPPED) schedule();
            return;
        }
        /* 默认 ignore（如 SIGCONT）：继续看下一个 pending */
    }
}
