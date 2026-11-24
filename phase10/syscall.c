    /* syscall.c — 系统调用分发（svc #0 → ESR.EC=0x15 → x8 为调用号）
      Phase 6 重构：switch 改为查 sys_call_table，越界/未实现返回 -ENOSYS；
      返回值一律遵循"负 errno"约定（失败为负值，成功 >=0）。 */
#include "syscall.h"
#include "pt_regs.h"
#include "proc.h"
#include "mm.h"
#include "vfs.h"
#include "signal.h"

    /* 统一回调签名：regs 是当前陷入内核的现场，a0-a2 是 x0-x2 传参 */
typedef long (*syscall_fn)(struct pt_regs *regs, long a0, long a1, long a2);

    /* 把用户空间路径拷进内核缓冲：逐字节走 copy_from_user（跨页也安全），
       最多 max 字节；含 NUL 返回 0，坏指针 -EFAULT，超长 -EINVAL。 */
static int copy_user_path(char *dst, const char *usr, int max) {
    if (!usr) return -EFAULT;
    for (int i = 0; i < max; i++) {
        if (copy_from_user(&dst[i], usr + i, 1) < 0) return -EFAULT;
        if (dst[i] == '\0') return 0;
    }
    dst[max - 1] = '\0';
    return -EINVAL;   /* 路径超过内核缓冲：教学实现直接拒绝 */
}

    /* open：把 path 查到 VFS，成功后装进当前进程 fd 表。flags 含写 → -EROFS。 */
static long sys_open_fn(struct pt_regs *regs, long path, long flags, long a2) {
    (void)regs; (void)a2;
    char pbuf[128];
    int r = copy_user_path(pbuf, (const char *)path, sizeof(pbuf));
    if (r < 0) return r;

    int err = 0;
    struct file *f = vfs_open_file(pbuf, (int)flags, &err);
    if (!f) return err;                          /* -ENOENT / -EROFS / -ENOMEM */
    int fd = vfs_fd_install(current->fd, f);
    if (fd < 0) { vfs_file_put(f); return fd; }  /* 表满 -EMFILE：回滚 file 对象 */
    return fd;
}

    /* read：按 fd 找 file 对象，经 ops 读入内核缓冲，再 copy_to_user。
       这样 console 与归档文件共用同一套路径，坏指针统一 -EFAULT。 */
static long sys_read_fn(struct pt_regs *regs, long fd, long buf, long len) {
    (void)regs;
    struct file *f = vfs_fd_get(current->fd, (int)fd);
    if (!f) return -EBADF;
    if (len < 0) return -EINVAL;

    char kbuf[256];
    long total = 0;
    while (total < len) {
        unsigned long n = (unsigned long)(len - total);
        if (n > sizeof(kbuf)) n = sizeof(kbuf);
        int r = f->ops->read(f, kbuf, (int)n);
        if (r < 0) return r;
        if (r == 0) break;                       /* 文件尾 */
        if (copy_to_user((void *)(buf + total), kbuf, (unsigned long)r) < 0)
            return -EFAULT;
        total += r;
    }
    return total;
}

    /* write：与 read 对称；缓冲区先拷进内核再交给后端（console 逐字节 UART）。 */
static long sys_write_fn(struct pt_regs *regs, long fd, long buf, long len) {
    (void)regs;
    struct file *f = vfs_fd_get(current->fd, (int)fd);
    if (!f) return -EBADF;
    if (len < 0) return -EINVAL;

    char kbuf[256];
    long total = 0;
    while (total < len) {
        unsigned long n = (unsigned long)(len - total);
        if (n > sizeof(kbuf)) n = sizeof(kbuf);
        if (copy_from_user(kbuf, (const void *)(buf + total), n) < 0)
            return -EFAULT;
        int r = f->ops->write(f, kbuf, (int)n);
        if (r < 0) return r;
        if (r == 0) break;
        total += r;
    }
    return total;
}

    /* close：释放 fd 槽（引用计数归零才 kfree file 对象）。 */
static long sys_close_fn(struct pt_regs *regs, long fd, long a1, long a2) {
    (void)regs; (void)a1; (void)a2;
    return vfs_fd_close(current->fd, (int)fd);
}

    /* lseek：委托后端 ops（常规文件可寻址；console 返回 -ESPIPE）。 */
static long sys_lseek_fn(struct pt_regs *regs, long fd, long off, long whence) {
    (void)regs;
    struct file *f = vfs_fd_get(current->fd, (int)fd);
    if (!f) return -EBADF;
    return f->ops->lseek(f, off, (int)whence);
}

    /* fstat：后端填 struct kstat（两字段），再拷回用户。 */
static long sys_fstat_fn(struct pt_regs *regs, long fd, long st, long a2) {
    (void)regs; (void)a2;
    struct file *f = vfs_fd_get(current->fd, (int)fd);
    if (!f) return -EBADF;
    struct kstat ks;
    int r = f->ops->fstat(f, &ks);
    if (r < 0) return r;
    if (copy_to_user((void *)st, &ks, sizeof(ks)) < 0) return -EFAULT;
    return 0;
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

    /* Phase 9：kill(pid, sig) —— 给目标置 pending，目标不存在 -ESRCH */
static long sys_kill_fn(struct pt_regs *regs, long pid, long sig, long a2) {
    (void)regs; (void)a2;
    return sys_kill((int)pid, (int)sig);
}

    /* signal(sig, handler, trampoline)：安装/清除用户 handler */
static long sys_signal_fn(struct pt_regs *regs, long sig, long handler, long tramp) {
    (void)regs;
    return sys_signal((int)sig, (unsigned long)handler, (unsigned long)tramp);
}

    /* sigprocmask(how, mask)：阻塞/解除/设置；返回旧 mask */
static long sys_sigprocmask_fn(struct pt_regs *regs, long how, long mask, long a2) {
    (void)regs; (void)a2;
    return sys_sigprocmask((int)how, (unsigned long)mask);
}

    /* sigreturn：handler 的返回 trampoline 触发，恢复信号帧里的现场 */
static long sys_sigreturn_fn(struct pt_regs *regs, long a0, long a1, long a2) {
    (void)a0; (void)a1; (void)a2;
    return sys_sigreturn(regs);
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
    /* Phase 8：文件 I/O */
    [SYS_OPEN]    = sys_open_fn,
    [SYS_READ]    = sys_read_fn,
    [SYS_CLOSE]   = sys_close_fn,
    [SYS_LSEEK]   = sys_lseek_fn,
    [SYS_FSTAT]   = sys_fstat_fn,
    /* Phase 9：信号 */
    [SYS_KILL]        = sys_kill_fn,
    [SYS_SIGNAL]      = sys_signal_fn,
    [SYS_SIGPROCMASK] = sys_sigprocmask_fn,
    [SYS_SIGRETURN]   = sys_sigreturn_fn,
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
