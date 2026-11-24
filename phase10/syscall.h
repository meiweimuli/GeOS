#pragma once
    /* syscall.h — 系统调用号、errno 约定与分发 */

    /* 系统调用号（沿用 Linux AArch64 ABI 的编号） */
#define SYS_WRITE   64
#define SYS_EXIT    93
#define SYS_BRK     214
#define SYS_FORK    220
#define SYS_EXECVE  221
#define SYS_GETPID  172
#define SYS_WAIT    260

    /* Phase 8：文件 I/O（沿用 Linux AArch64 编号；arm64 无 open，取 openat 的号 56） */
#define SYS_OPEN    56
#define SYS_CLOSE   57
#define SYS_LSEEK   62
#define SYS_READ    63
#define SYS_FSTAT   80

    /* Phase 9：信号（沿用 Linux AArch64 编号） */
#define SYS_KILL        129   /* kill(pid, sig) */
#define SYS_SIGNAL      134   /* signal(sig, handler, tramp)（rt_sigaction 简版） */
#define SYS_SIGPROCMASK 135   /* sigprocmask(how, mask)（rt_sigprocmask 简版） */
#define SYS_SIGRETURN   139   /* sigreturn()：由用户 trampoline 触发 */

    /* 表长：覆盖最大编号 SYS_WAIT(260)，未实现项填 NULL 由分发返回 -ENOSYS */
#define SYS_CALL_TABLE_SIZE 300

    /* ---- errno 常量（Linux 值，Phase 6 起内核以负 errno 返回） ---- */
#define EPERM   1   /* 操作不允许 */
#define ENOENT  2   /* 无此文件 */
#define ESRCH   3   /* 无此进程（kill 的目标不存在） */
#define ECHILD  10  /* 没有子进程 */
#define EIO     5   /* I/O 错误 */
#define E2BIG   7   /* 参数列表过长 */
#define ENOMEM  12  /* 内存不足 */
#define EACCES  13  /* 权限不足 */
#define EFAULT  14  /* 非法地址（坏指针） */
#define EBADF   9   /* 非法文件描述符 */
#define EINVAL  22  /* 非法参数 */
#define EMFILE  24  /* 打开的文件过多（fd 表满） */
#define ESPIPE  29  /* 不可寻址（管道/字符设备 lseek） */
#define EROFS   30  /* 只读文件系统 */
#define ENOSYS  38  /* 系统调用未实现 */

struct pt_regs;
void handle_syscall(struct pt_regs *regs);
