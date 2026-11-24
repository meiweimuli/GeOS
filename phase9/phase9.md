# GeOS Phase 9 详解：信号机制

> Phase 6 让用户 fault 直接杀进程，进程只能"死"，不能"被通知后自己处理"。
> Phase 9 交付最小信号机制：**pending/mask/handler 表**、`kill/signal/sigreturn`
> 系统调用、**用户栈 sigframe + trampoline** 递达，以及与用户 fault 的联动
> （SIGSEGV 有 handler 就恢复，没有就按 signal 终止）。
>
> 对应《操作系统》里：异步事件通知、进程上下文的"保存-跳转-恢复"、
> 信号帧与 trampoline、可捕获性/屏蔽语义、fault → 信号的映射。

---

## 0. 与 phase8 的差异

| 维度 | phase8 | phase9（本阶段） | 原因 |
|------|--------|-------------------|------|
| 用户 fault | 直接 `kill_current_process` | 转成 SIGSEGV：有 handler 则递达；无则按默认动作终止 | fault 与信号统一 |
| 信号状态 | 无 | 每进程 `pending`/`mask`/`sig_skip` + `sigact[NSIG]` | 信号模型基础 |
| 系统调用 | 文件 I/O | 新增 `kill`/`signal`/`sigprocmask`/`sigreturn` | 用户可发信号/装 handler |
| handler 运行 | 无 | 用户栈构造 `sigframe`，`eret` 进用户 handler | 进程上下文执行 |
| 恢复 | 无 | handler 返回 → libmini trampoline → `sigreturn` 恢复现场 | "进得去、回得来" |
| SIGKILL/SIGSTOP | 无 | 不可捕获、不可屏蔽；SIGSTOP 可暂停/SIGCONT 唤醒 | POSIX 语义子集 |
| mask | 无 | `sigprocmask` + handler 期间自动屏蔽自身 | 延迟递达 |
| 任务上限 | 12 | 16 | 11 个演示进程 + kill-demo 的 fork 子进程 |
| 演示 | hello/args/cat/ls/exec/crash/float | 再加 handler-sigsegv / kill-demo / mask-demo | 覆盖三类信号场景 |

---

## 1. 文件清单（`diff -rq phase8/ phase9/`，排除构建产物）

新增：
```
signal.h
signal.c
user/handler-sigsegv.c
user/kill-demo.c
user/mask-demo.c
```

修改：
```
Makefile
kernel.c
proc.h
proc.c
syscall.h
syscall.c
vectors.S
tools/mkinitramfs.py
tools/regen_user.py
user/Makefile
user/mini.h
user/mini_syscall.S
user/mini_syscall.c
```

生成（脚本见 §13）：
```
initramfs_data.c / initramfs_data.h
user_elf.c / user_elf.h
```

下面每个新增/修改的源文件都有对应讲解代码块。

---

## 2. `signal.h`：信号号、状态与接口

```c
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

#define SIG_DFL  0UL  /* 默认动作 */
#define SIG_IGN  1UL  /* 忽略 */

    /* handler 表项：用户 handler 地址 + 用户态 sigreturn trampoline 地址 */
struct sigaction {
    unsigned long handler;
    unsigned long tramp;
};

    /* 用户栈上的信号帧：保存被中断的完整现场 + 信号号 + 旧 mask + 魔数 */
struct sigframe {
    struct pt_regs regs;   /* 被中断时的 34 个寄存器现场（272B） */
    unsigned long signum;  /* 本次递达的信号号 */
    unsigned long mask;    /* 递达前的 mask（sigreturn 时恢复） */
    unsigned long magic;   /* 校验魔数：0x53494746 ("SIGF") */
};
```

- **为什么 handler 表里还要存 tramp**：kernel 递达时要把 handler 的返回地址
  （x30）设成"发 sigreturn 的那小段用户代码"；这段代码属于用户程序的地址空间，
  只能由 libmini 提供并在 `signal()` 时把地址传给内核。
- **帧布局**：`pt_regs`（272B）+ signum + mask + magic = 296B。
  帧从用户 sp 向下压，handler 在新 sp（帧底）之上运行，互不覆盖。
- 用 32 位位图表示信号集合：`1UL << sig`，因此 `NSIG=32`。

---

## 3. `signal.c`：状态管理

### 3.1 task 初始化 / fork 继承 / exec 复位

```c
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
```

- `proc_init`/`thread_create`/`thread_create_user` 都调用 `signal_task_init`，
  保证每个新任务从"无挂起、无屏蔽、全默认"开始。
- fork 复制 handler 表与 mask：子进程可以继续使用父进程装的 handler。
- exec 复位 handler：新程序映像不能沿用旧程序的 handler 地址（地址空间已换）。

### 3.2 kill / signal / sigprocmask

```c
int signal_raise(struct task_struct *t, int sig) {
    if (!t || !signal_valid(sig)) return -EINVAL;
    t->pending |= sigbit(sig);
    if ((sig == SIGKILL || sig == SIGCONT) && t->state == TASK_STOPPED)
        t->state = TASK_RUNNABLE;          /* 让 stopped 进程有机会处理 */
    return 0;
}

long sys_kill(int pid, int sig) {
    if (!signal_valid(sig)) return -EINVAL;   /* 非法信号号 */
    struct task_struct *t = proc_find(pid);
    if (!t) return -ESRCH;                    /* 无此进程 */
    return signal_raise(t, sig);
}

long sys_signal(int sig, unsigned long handler, unsigned long tramp) {
    if (!signal_valid(sig)) return -EINVAL;
    if (!signal_catchable(sig)) return -EINVAL;   /* SIGKILL/SIGSTOP 拒绝 */
    if (handler != SIG_DFL && handler != SIG_IGN && tramp == 0) return -EINVAL;
    unsigned long old = current->sigact[sig].handler;
    current->sigact[sig].handler = handler;
    current->sigact[sig].tramp = tramp;
    if (handler == SIG_IGN) current->pending &= ~sigbit(sig);
    return (long)old;                         /* 返回旧 handler（POSIX） */
}

long sys_sigprocmask(int how, unsigned long mask) {
    /* SIGKILL/SIGSTOP 不可屏蔽：无论用户传什么，这两位始终为 0 */
    mask &= ~(sigbit(SIGKILL) | sigbit(SIGSTOP));
    unsigned long old = current->mask;
    if (how == SIG_BLOCK)        current->mask |= mask;
    else if (how == SIG_UNBLOCK) current->mask &= ~mask;
    else if (how == SIG_SETMASK) current->mask = mask;
    else return -EINVAL;
    return (long)old;
}
```

- `kill` 只"置 pending"，不立即跳转：信号在**返回用户态前**统一递达，
  避免在任意内核调用栈深处构造用户帧。
- `signal(SIGKILL, h)`/`signal(SIGSTOP, h)` 必须 `-EINVAL`（不可捕获）。
- mask 是位图；`SIGKILL/SIGSTOP` 永远不能被屏蔽，所以先清掉这两位。

### 3.3 sigreturn：恢复被中断现场

```c
long sys_sigreturn(struct pt_regs *regs) {
    struct sigframe kf;
    if (copy_from_user(&kf, (void *)regs->sp, sizeof(kf)) < 0) return -EFAULT;
    if (kf.magic != SIGFRAME_MAGIC) return -EFAULT;

    current->mask = kf.mask;                /* 恢复递达前的屏蔽字 */
    unsigned long x0 = kf.regs.x[0];        /* 恢复后的 x0（分发器会写回） */
    copy_ptregs(regs, &kf.regs);
    return (long)x0;
}
```

- trampoline 发 `svc` 时，trapframe 里的 `sp` 正好是信号帧地址（handler 遵守
  AAPCS64 会恢复 sp），所以 `regs->sp` 可直接当作帧指针。
- 恢复 **全部 31 个通用寄存器 + sp + pc + pstate**；返回 x0 后，
  系统调用分发器会把 `regs->x[0]` 写成它，因此 x0 也被正确恢复。
- `magic` 防止用户程序在非帧地址误调 sigreturn，避免读垃圾后 `eret` 到野地址。
- 注意 `copy_ptregs`：内核 freestanding 没有 memcpy，而结构体赋值会生成 `memcpy`
  调用；这里显式按 8 字节循环复制。

### 3.4 递达：构造 sigframe 并进入 handler

```c
static void deliver_frame(struct pt_regs *regs, int sig, unsigned long handler,
                          unsigned long tramp, int skip_instruction) {
    struct sigframe kf;
    copy_ptregs(&kf.regs, regs);           /* 保存被中断的完整现场 */
    kf.signum = (unsigned long)sig;
    kf.mask = current->mask;               /* 旧 mask：sigreturn 时恢复 */
    kf.magic = SIGFRAME_MAGIC;
    if (skip_instruction) kf.regs.pc += 4; /* fault 恢复：跳过触发故障的指令 */

    unsigned long frame = (regs->sp - sizeof(kf)) & ~15UL;   /* 帧底，16B 对齐 */
    if (copy_to_user((void *)frame, &kf, sizeof(kf)) < 0) {
        proc_terminate_with_signal(regs, SIGSEGV);           /* 栈不可写 */
        return;
    }

    current->mask |= sigbit(sig);          /* handler 期间自动屏蔽自身 */
    regs->sp = frame;                      /* handler 栈顶 = 帧底 */
    regs->pc = handler;                    /* eret 进入用户 handler */
    regs->pstate = 0;                      /* EL0t */
    regs->x[0] = (unsigned long)sig;       /* handler(signum) */
    regs->x[30] = tramp;                   /* handler 返回 → trampoline → sigreturn */
}
```

用户栈布局（向下生长）：

```
        高地址
      ┌──────────────────────┐  ← 原用户 sp
      │  sigframe (296B)     │     保存的 pt_regs / signum / mask / magic
      ├──────────────────────┤  ← frame = 新 sp（16B 对齐）
      │  handler 的栈帧 ↓    │
      └──────────────────────┘
        低地址
```

- 帧放在**新 sp 之上**，handler 压栈向下，不会覆盖自己的恢复现场。
- `skip_instruction`：如果是 fault（而不是 kill）触发的信号，恢复点设为
  `pc+4`，跳过那条触发 abort 的指令。否则 sigreturn 回到同一指令 → 再次 fault
  → 无限循环。这是教学实现的可恢复 SIGSEGV 简化（真实系统靠 `sigsetjmp/longjmp`
  或改写 ucontext）。

### 3.5 signal_deliver：递达点与默认动作

```c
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
        if (h != SIG_DFL && h != SIG_IGN) {       /* 用户 handler */
            int skip = (t->sig_skip & bit) != 0;
            t->sig_skip &= ~bit;
            deliver_frame(regs, sig, h, t->sigact[sig].tramp, skip);
            return;
        }
        if (h == SIG_IGN) continue;                /* 显式忽略 */

        int act = default_action(sig);
        if (act == 1) { proc_terminate_with_signal(regs, sig); return; }  /* 终止 */
        if (act == 2) {                            /* SIGSTOP：暂停 */
            t->state = TASK_STOPPED;
            while (t->state == TASK_STOPPED) schedule();
            return;
        }
        /* 默认 ignore（如 SIGCONT）：继续看下一个 pending */
    }
}
```

- 每次只递达**一个**信号，然后立即返回（该 eret 进 handler）。
  handler 里再发生系统调用返回时，会再次进入本函数处理下一个 pending。
- 被 mask 的信号保留 pending，之后 `sigprocmask` 解除屏蔽时自然递达。
- 默认动作表：`SIGKILL/SIGSEGV/SIGILL/SIGFPE/SIGINT/SIGTERM/USR* → terminate`，
  `SIGSTOP → stop`，`SIGCONT → ignore`（仅用于唤醒）。
- SIGSTOP 用 `while (state==STOPPED) schedule()` 忙等；SIGCONT/SIGKILL 会把
  状态改回 RUNNABLE，循环才退出（本阶段没有完整 job control，文档明示）。

---

## 4. `proc.h` / `proc.c`：信号字段与终止路径

### 4.1 task_struct 新增信号状态

```c
struct task_struct {
    /* ... cpu_context / state / tid / kstack / pg_dir / brk / fp_ctx / fd ... */
    unsigned long pending;           /* 挂起信号位图（1<<signum） */
    unsigned long mask;              /* 屏蔽字位图：置位表示暂不递达 */
    unsigned long sig_skip;          /* fault 递达后需跳过故障指令的信号位图 */
    struct sigaction sigact[NSIG];   /* 每信号 handler + 用户 trampoline */
};
```

- 新字段追加在 `fd[]` 之后，`fp_ctx` 仍在偏移 0xa0，`sched.S` 的
  `FP_CTX_OFF=160` 不受影响（proc.c 有编译期 offsetof 校验）。

### 4.2 生命周期挂接

```c
    /* proc_init：idle 也初始化信号状态 */
    signal_task_init(&tasks[0]);

    /* thread_create / thread_create_user：新任务默认状态 */
    signal_task_init(t);

    /* sys_fork：子进程继承 pending/mask/handler 表 */
    signal_task_fork(t, current);

    /* sys_execve：新映像复位已捕获 handler */
    signal_task_exec(current);
```

### 4.3 统一的信号终止路径

```c
void proc_terminate_with_signal(struct pt_regs *regs, int signum) {
    (void)regs;
    kprintf("!!! signal %d: terminating PID %d\n", signum, current->tid);
    exit_process(current, 128 + signum);   /* 以"128+信号"风格记录死因 */
    current->state = TASK_KILLED;
    vfs_fd_close_all(current->fd);
    queue_zombie_for_reap(current);        /* 延迟回收，不在自己栈上 free */
    irq_disable();
    schedule();
    while (1) {}
}

void kill_current_process(struct pt_regs *regs, unsigned long ec, unsigned long far) {
    kprintf("!!! User fault PID=%d PC=0x%x FAR=0x%x EC=0x%x !!!\n", ...);
    proc_terminate_with_signal(regs, SIGSEGV);   /* 统一走信号终止 */
}
```

- 信号终止与 P6 的 fault 终止共用同一套"置 KILLED → 延迟队列 → schedule"逻辑，
  避免在正在使用的内核栈/页表上释放资源。
- `proc_find(tid)` 供 `kill` 查找目标；FREE 槽位不命中。

---

## 5. `vectors.S`：返回 EL0 前的递达点

```asm
common_sync_el0:
    SAVE_EL0
    mov  x0, sp
    mov  x1, #0
    bl   handle_exception
    /* Phase 9：返回 EL0 前的信号递达点（syscall 返回 / 用户 fault 都经过这里） */
    mov  x0, sp
    bl   signal_deliver
    RESTORE_EL0

common_irq_el0:
    SAVE_EL0
    mov  x0, sp
    mov  x1, #0
    bl   handle_irq
    /* 时钟中断把忙等的进程打断后，也在这里递达 kill 过来的信号 */
    mov  x0, sp
    bl   signal_deliver
    RESTORE_EL0

ret_from_fork:
    /* ... 恢复 FP 现场 ... */
9:
    mov  x0, sp
    bl   signal_deliver
    RESTORE_EL0
```

- 三个入口覆盖：**系统调用返回**、**中断返回**、**调度首次切入用户任务**。
- `x0 = sp` 指向内核栈上的 `pt_regs`；`signal_deliver` 直接改写它，
  随后 `RESTORE_EL0` 就按新现场 eret（进 handler 或恢复原处）。
- `bl` 会破坏 x0-x18/x30，但 `RESTORE_EL0` 从栈上重新加载全部寄存器，安全。
- 若 `signal_deliver` 走终止路径，它 `schedule()` 切走、不再返回，后续
  `RESTORE_EL0` 不会执行。

---

## 6. `kernel.c`：用户 fault → SIGSEGV

```c
    if (from_el0 && (ec == 0x20 || ec == 0x21 || ec == 0x24 || ec == 0x25)) {
        kprintf("!!! User fault PID=%d PC=0x%x FAR=0x%x EC=0x%x -> signal %d\n",
                current->tid, (int)regs->pc, (int)far, (int)ec, SIGSEGV);
        signal_mark_fault(current, SIGSEGV);   /* 递达时恢复 pc+4 */
        signal_raise(current, SIGSEGV);
        return;                                /* common_sync_el0 随后递达 */
    }
```

- 用户 abort（指令/数据 abort）统一映射为 SIGSEGV，不再直接杀进程。
- `signal_mark_fault` 记下"这是一次 fault"，递达时让帧里的 pc +4，
  这样 handler 返回后能越过故障指令继续执行。
- 无 handler 时，`signal_deliver` 走默认终止，打印 `signal 11` 并复用 P6 隔离路径。

---

## 7. `syscall.h` / `syscall.c`：四个新系统调用

### 7.1 编号与 errno

```c
#define SYS_KILL        129   /* kill(pid, sig) */
#define SYS_SIGNAL      134   /* signal(sig, handler, tramp)（rt_sigaction 简版） */
#define SYS_SIGPROCMASK 135   /* sigprocmask(how, mask)（rt_sigprocmask 简版） */
#define SYS_SIGRETURN   139   /* sigreturn()：由用户 trampoline 触发 */

#define ESRCH   3   /* 无此进程（kill 的目标不存在） */
```

- 沿用 Linux AArch64 编号，便于和真实 ABI 对照。
- `signal` 的第三个参数是 trampoline 地址；内核只读 x0-x2，正好容纳三个参数。

### 7.2 分发表

```c
static long sys_kill_fn(struct pt_regs *regs, long pid, long sig, long a2) {
    (void)regs; (void)a2;
    return sys_kill((int)pid, (int)sig);
}
static long sys_signal_fn(struct pt_regs *regs, long sig, long handler, long tramp) {
    (void)regs;
    return sys_signal((int)sig, (unsigned long)handler, (unsigned long)tramp);
}
static long sys_sigprocmask_fn(struct pt_regs *regs, long how, long mask, long a2) {
    (void)regs; (void)a2;
    return sys_sigprocmask((int)how, (unsigned long)mask);
}
static long sys_sigreturn_fn(struct pt_regs *regs, long a0, long a1, long a2) {
    (void)a0; (void)a1; (void)a2;
    return sys_sigreturn(regs);
}

    /* 表项 */
    [SYS_KILL]        = sys_kill_fn,
    [SYS_SIGNAL]      = sys_signal_fn,
    [SYS_SIGPROCMASK] = sys_sigprocmask_fn,
    [SYS_SIGRETURN]   = sys_sigreturn_fn,
```

- `sigreturn` 直接把 trapframe 指针交给实现，因为它要改写全部寄存器现场。
- 分发器最后仍会写 `regs->x[0] = ret`；`sys_sigreturn` 特意返回恢复后的 x0，
  因此不会破坏现场。

---

## 8. `user/mini.h`：用户侧信号接口

```c
#define SYS_KILL        129
#define SYS_SIGNAL      134
#define SYS_SIGPROCMASK 135
#define SYS_SIGRETURN   139

#define SIGSEGV  11
#define SIGKILL  9
#define SIGUSR1  10
#define SIGSTOP  19
/* ... */

#define SIG_DFL  0UL
#define SIG_IGN  1UL
#define SIG_ERR  ((sighandler_t)-1)
#define SIG_BLOCK   0
#define SIG_UNBLOCK 1
#define SIG_SETMASK 2

typedef void (*sighandler_t)(int);
sighandler_t signal(int sig, sighandler_t handler);
int kill(int pid, int sig);
int raise(int sig);
long sigprocmask(int how, unsigned long mask);
```

- 用户侧信号号/常量必须与内核 `signal.h` 一致，这是 ABI 契约的一部分。
- `signal()` 返回旧 handler；失败返回 `SIG_ERR` 并设置 errno。

---

## 9. `user/mini_syscall.S`：sigreturn trampoline

```asm
.global __sigreturn_trampoline
.type __sigreturn_trampoline, %function
__sigreturn_trampoline:
    mov  x8, #139             /* x8 = SYS_SIGRETURN */
    svc  #0                   /* 陷入内核，恢复现场后 ERET 回被中断点 */
    b    .                    /* 防御：sigreturn 失败时死循环 */
```

- 它是**普通用户代码**，被编进每个用户程序；`signal()` 把它的地址传给内核。
- 内核递达时把 handler 的 `x30` 设为该地址：handler 执行 `ret` 即跳到这里。
- 为什么不用内核直接调 sigreturn：handler 是用户函数，必须遵守用户态调用约定；
  用 LR 返回 trampoline 是最小、最贴近真实系统的做法。

---

## 10. `user/mini_syscall.c`：wrapper

```c
extern void __sigreturn_trampoline(void);

sighandler_t signal(int sig, sighandler_t handler) {
    long r = syscall(SYS_SIGNAL, (long)sig, (long)handler,
                     (long)__sigreturn_trampoline, 0);
    if (r < 0) { errno = (int)(-r); return SIG_ERR; }
    return (sighandler_t)r;         /* 旧 handler */
}

int kill(int pid, int sig) {
    return (int)set_errno(syscall(SYS_KILL, (long)pid, (long)sig, 0, 0));
}

int raise(int sig) {
    return kill(getpid(), sig);
}

long sigprocmask(int how, unsigned long mask) {
    return set_errno(syscall(SYS_SIGPROCMASK, (long)how, (long)mask, 0, 0));
}
```

- `signal()` 必须把 trampoline 地址一起传下去，否则内核无法安排 handler 的返回。
- `raise` 只是 `kill(getpid(), sig)` 的语法糖。
- 继续沿用 P7 的 errno 契约：失败返回 -1 并设 errno。

---

## 11. 演示程序

### 11.1 `user/handler-sigsegv.c`：捕获 SIGSEGV

```c
static void on_segv(int sig) {
    hits++;
    printf("[handler-sigsegv] caught signal %d (hit %d), resuming\n", sig, (int)hits);
}

int main(int argc, char *argv[]) {
    sighandler_t old = signal(SIGSEGV, on_segv);
    sighandler_t bad = signal(SIGKILL, on_segv);   /* 必须被拒绝 */
    printf("[handler-sigsegv] signal(SIGKILL) rejected=%d (expect 1)\n", bad == SIG_ERR);

    volatile int *p = (volatile int *)0;
    *p = 42;                                       /* fault → SIGSEGV → handler */
    printf("[handler-sigsegv] resumed after fault, hits=%d\n", (int)hits);
}
```

- 输出证明：handler 收到 signum=11，返回后进程从 `*p=42` 之后继续，没有再次崩溃。
- `signal(SIGKILL, ...)` 返回 `SIG_ERR`，证明不可捕获规则。

### 11.2 `user/kill-demo.c`：跨进程通知

```c
static volatile int got;
static void on_usr1(int sig) { got++; printf("[kill-demo] child handler got signal %d\n", sig); }

int main(...) {
    int bad_pid = kill(99999, SIGUSR1);            /* -1/ESRCH */
    int bad_sig = kill(getpid(), 999);             /* -1/EINVAL */

    long pid = fork();
    if (pid == 0) {
        signal(SIGUSR1, on_usr1);
        while (!got) { /* 用户态忙等，靠 IRQ 返回点递达 */ }
        exit(0);
    }
    kill((int)pid, SIGUSR1);
    wait(&st);
    printf("[kill-demo] parent reaped pid=%d status=%d\n", ...);
}
```

- 子进程在用户态忙等，信号由**时钟中断返回 EL0 的递达点**处理，
  证明派发点不止 syscall 返回。
- 错误参数路径同时被验证：不存在的 pid → ESRCH，非法信号号 → EINVAL。

### 11.3 `user/mask-demo.c`：屏蔽 → 挂起 → 解除 → 递达

```c
int main(...) {
    signal(SIGUSR1, on_usr1);
    unsigned long bit = 1UL << SIGUSR1;

    sigprocmask(SIG_BLOCK, bit);          /* 屏蔽 */
    raise(SIGUSR1);                       /* pending，但不递达 */
    printf("[mask-demo] sent SIGUSR1 while masked; got=%d (expect 0)\n", (int)got);
    for (volatile long i = 0; i < 30000000; i++) {}
    printf("[mask-demo] still masked; got=%d (expect 0)\n", (int)got);

    sigprocmask(SIG_UNBLOCK, bit);        /* 解除 → 返回 EL0 前递达 */
    printf("[mask-demo] unblocked; got=%d (expect 1)\n", (int)got);
}
```

- 输出顺序证明 mask 生效：`sent`/`still masked` 时 got=0，
  `handler: delivered` 出现在 `unblocked` 打印之前（同一 syscall 返回点递达）。

---

## 12. `user/Makefile` / `tools/*`：构建接线

### 12.1 `user/Makefile`

```make
PROGS := hello.elf args.elf cat.elf ls.elf exec.elf malloc-test.elf crash.elf float.elf \
         handler-sigsegv.elf kill-demo.elf mask-demo.elf
```

- 新演示只依赖 libmini 新增的 `signal/kill/raise/sigprocmask`，构建规则不变。

### 12.2 `tools/mkinitramfs.py`

```python
PROGRAMS = [
    ("hello", "user/hello.elf"),
    ("args",  "user/args.elf"),
    ("cat",   "user/cat.elf"),
    ("ls",    "user/ls.elf"),
    ("exec",  "user/exec.elf"),
    ("crash", "user/crash.elf"),
    ("float", "user/float.elf"),
    ("handler-sigsegv", "user/handler-sigsegv.elf"),
    ("kill-demo", "user/kill-demo.elf"),
    ("mask-demo", "user/mask-demo.elf"),
]
```

- 归档条目从 9 个增加到 12 个（10 程序 + motd + INDEX），仍用真实 `cpio -H newc`。

### 12.3 `tools/regen_user.py`

```python
ENTRIES = [
    # ...
    ("crash",       "user/crash.elf",       "crash"),
    ("float",       "user/float.elf",       "float"),
    ("handler_segv","user/handler-sigsegv.elf","handler-sigsegv"),
    ("kill_demo",   "user/kill-demo.elf",   "kill-demo"),
    ("mask_demo",   "user/mask-demo.elf",   "mask-demo"),
]
```

- 回退数组与 initramfs 同步扩到 10 个程序；C 名不能带 `-`，故用下划线。

---

## 13. 编译与运行

### Windows (PowerShell / CMD)
```powershell
# 在 phase9 目录
make
qemu-system-aarch64 -M virt -cpu cortex-a53 -nographic -kernel kernel.bin
```

### macOS / Linux
```bash
# 在 phase9 目录
make
qemu-system-aarch64 -M virt -cpu cortex-a53 -nographic -kernel kernel.bin &
QPID=$!; sleep 12; kill $QPID
```

单独重建用户程序 / 归档：
```bash
make -C user
make regen-initramfs
make
```

调试：
```bash
make qemugdb          # QEMU 停住，GDB stub :1234
```

---

## 14. 真实 QEMU 输出（`make && qemu`，节选）

```
Hello GeOS Phase 9!
mm: RAM [0x40000000 - 0x48000000] size=128 MB
mm: kernel_end=0x40321000 free_pages=31967
mmu: enabled (identity map RAM + UART)
heap: ready
initramfs: 12 files
  [initramfs] /bin/hello (23184 bytes)
  ...
  [initramfs] /bin/handler-sigsegv (23856 bytes)
  [initramfs] /bin/kill-demo (24432 bytes)
  [initramfs] /bin/mask-demo (23936 bytes)
  [initramfs] /motd.txt (180 bytes)
  [initramfs] /INDEX (131 bytes)
...
!!! User fault PID=6 PC=0x400030 FAR=0x0 EC=0x24 -> signal 11
!!! signal 11: terminating PID 6
[handler-sigsegv] pid=9 installed SIGSEGV handler (old=0)
[handler-sigsegv] signal(SIGKILL) rejected=1 (expect 1)
[handler-sigsegv] about to write NULL...
!!! User fault PID=9 PC=0x4000e0 FAR=0x0 EC=0x24 -> signal 11
[handler-sigsegv] caught signal 11 (hit 1), resuming
[handler-sigsegv] resumed after fault, hits=1
[handler-sigsegv] alive pid=9 hits=1
[kill-demo] kill(99999) -> -1 errno=3 (expect -1/3)
[kill-demo] kill(sig=999) -> -1 errno=22 (expect -1/22)
[mask-demo] pid=11 blocked SIGUSR1 (old mask=0x0)
[mask-demo] sent SIGUSR1 while masked; got=0 (expect 0)
[mask-demo] still masked; got=0 (expect 0)
[mask-demo] handler: delivered signal 10
[mask-demo] unblocked; got=1 (expect 1)
[kill-demo] parent pid=10 will kill child 13
[kill-demo] child pid=13 waiting for SIGUSR1
[kill-demo] kill(child,SIGUSR1) -> 0
[kill-demo] child handler got signal 10
[kill-demo] child exiting after got=1
[kill-demo] parent reaped pid=13 status=0
```

对照验收：
- `crash`（无 handler）→ `signal 11: terminating`，其他进程继续（任务 4.1）；
- `handler-sigsegv` 捕获后 `resumed after fault`（任务 3.1/3.3/4.1）；
- `kill(99999)`/`kill(sig=999)` 的 errno（任务 2.1/2.3）；
- `signal(SIGKILL)` 被拒绝（任务 2.2）；
- mask-demo 的 pending→解除→递达（任务 3.2 的 mask 语义）；
- kill-demo 的跨进程通知与 fork/wait（任务 3.2 IRQ 返回点递达）。

---

## 15. 已知限制

- 每个信号只保留**一个 pending 位**，不排队（标准信号语义）。
- 不做真正的信号栈/`SA_ONSTACK`、不嵌套保存多个 sigframe（不同信号可简单嵌套）。
- SIGSEGV 恢复采用"跳过故障指令（pc+4）"的教学简化；真实程序需要
  `sigsetjmp/longjmp` 或可修改的 `ucontext`。
- SIGSTOP/SIGCONT 只是最小暂停/唤醒，无进程组/job control。
- 信号只在三个返回 EL0 的入口递达，不在内核任意点异步抢占。
- `struct sigframe` 固定 296B；用户栈接近页底时可能无法递达（会按 SIGSEGV 终止）。
