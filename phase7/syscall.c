    /* syscall.c — 系统调用分发（svc #0 → ESR.EC=0x15 → x8 为调用号）
      Phase 6 重构：switch 改为查 sys_call_table，越界/未实现返回 -ENOSYS；
      返回值一律遵循"负 errno"约定（失败为负值，成功 >=0）。 */
#include "syscall.h"
#include "pt_regs.h"
#include "proc.h"
#include "uart.h"
#include "mm.h"

    /* 统一回调签名：regs 是当前陷入内核的现场，a0-a2 是 x0-x2 传参 */
typedef long (*syscall_fn)(struct pt_regs *regs, long a0, long a1, long a2);

    /* write：fd 必须是 1/2（stdout/stderr）。buf 是用户指针，必须经 copy_from_user
      逐块拷进内核缓冲再送 UART，绝不裸解引用用户地址（坏指针 → -EFAULT）。 */
static long sys_write_fn(struct pt_regs *regs, long fd, long buf, long len) {
    (void)regs;
    if (fd != 1 && fd != 2) return -EBADF;
    char wbuf[256];                  /* 内核栈缓冲，分块拷贝 */
    long total = 0;
    while (total < len) {
        unsigned long n = (unsigned long)(len - total);
        if (n > 256) n = 256;
        if (copy_from_user(wbuf, (const void *)(buf + total), n) < 0) return -EFAULT;
        for (unsigned long i = 0; i < n; i++) uart_putchar(wbuf[i]);
        total += (long)n;
    }
    return total;                    /* 成功返回写入字节数 */
}

    /* exit：置退出码后线程退出（thread_exit 内部切走，不返回） */
static long sys_exit_fn(struct pt_regs *regs, long code, long a1, long a2) {
    (void)regs; (void)a1; (void)a2;
    return sys_exit((int)code);
}

static long sys_getpid_fn(struct pt_regs *regs, long a0, long a1, long a2) {
    (void)regs; (void)a0; (void)a1; (void)a2;
    return current ? current->tid : -1;
}

static long sys_fork_fn(struct pt_regs *regs, long a0, long a1, long a2) {
    (void)a0; (void)a1; (void)a2;
    return sys_fork(regs);
}

static long sys_execve_fn(struct pt_regs *regs, long path, long argv, long envp) {
    return sys_execve(regs, (const char *)path, (const char **)argv, (const char **)envp);
}

static long sys_wait_fn(struct pt_regs *regs, long status, long a1, long a2) {
    (void)a1; (void)a2;
    return sys_wait(regs, (int *)status);
}

static long sys_brk_fn(struct pt_regs *regs, long addr, long a1, long a2) {
    (void)regs; (void)a1; (void)a2;
    return sys_brk((unsigned long)addr);
}

    /* 系统调用表：下标即系统调用号，未实现项为 NULL（分发时 → -ENOSYS）。
      设计目标（D7）：P7 起系统调用快速增长，查表比 switch 更可维护。 */
static const syscall_fn sys_call_table[SYS_CALL_TABLE_SIZE] = {
    [SYS_WRITE]   = sys_write_fn,
    [SYS_EXIT]    = sys_exit_fn,
    [SYS_GETPID]  = sys_getpid_fn,
    [SYS_FORK]    = sys_fork_fn,
    [SYS_EXECVE]  = sys_execve_fn,
    [SYS_WAIT]    = sys_wait_fn,
    [SYS_BRK]     = sys_brk_fn,
};

    /* x0-x7 传参，x8 为调用号，返回值放 x0（通过 regs->x[0] 返回 EL0） */
void handle_syscall(struct pt_regs *regs) {
    long num = regs->x[8];
    long ret;
    if (num < 0 || num >= SYS_CALL_TABLE_SIZE || !sys_call_table[num])
        ret = -ENOSYS;               /* 越界或未实现：负 errno，不崩内核 */
    else
        ret = sys_call_table[num](regs, regs->x[0], regs->x[1], regs->x[2]);
    regs->x[0] = ret;                /* 返回值写回 x0，经 RESTORE_EL0 回到用户态 */
}
