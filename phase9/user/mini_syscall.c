    /* user/mini_syscall.c — 系统调用的 C wrapper 与 errno 契约
      约定（与 P6 内核一致）：内核成功返回非负值；失败返回负 errno。
      本层把负值翻译成 POSIX 风格：
        ret < 0  →  errno = -ret;  返回值 = -1
        ret >= 0 →  原样返回（并保持 errno 不变）
      这样用户程序写 `if (write(...) < 0) perror 风格检查 errno` 才成立。 */
#include "mini.h"

int errno;   /* 全局错误码：位于 .bss，crt0 在 main 之前清零 */

    /* 统一的返回值翻译：所有 wrapper 都过这里，避免每处重复判断 */
static long set_errno(long ret) {
    if (ret < 0) {
        errno = (int)(-ret);   /* 内核负值取绝对值存入 errno */
        return -1;             /* POSIX 约定：失败返回 -1 */
    }
    return ret;                /* 成功：原样返回（可能是字节数、pid、brk 等） */
}

    /* write：把 count 字节从 buf 写到 fd（本阶段只用 fd=1 控制台） */
long write(int fd, const void *buf, size_t count) {
    return set_errno(syscall(SYS_WRITE, (long)fd, (long)buf, (long)count, 0));
}

    /* brk：查询/设置程序断点。addr==0 表示查询当前值。
       成功返回新断点地址；失败返回 (void*)-1 并设置 errno。 */
void *brk(void *addr) {
    long r = set_errno(syscall(SYS_BRK, (long)addr, 0, 0, 0));
    return (void *)r;   /* 失败时 r 就是 -1（(void*)-1），调用者按标准语义判断 */
}

int getpid(void) {
    return (int)set_errno(syscall(SYS_GETPID, 0, 0, 0, 0));
}

int fork(void) {
    return (int)set_errno(syscall(SYS_FORK, 0, 0, 0, 0));
}

    /* execve：path 在 P6/P7 是嵌入镜像名（P8 才接文件系统路径） */
int execve(const char *path, char *const argv[], char *const envp[]) {
    return (int)set_errno(syscall(SYS_EXECVE, (long)path, (long)argv, (long)envp, 0));
}

    /* wait：等待任一子进程退出，status 写回调用者的 int*（内核 copy_to_user） */
int wait(int *status) {
    return (int)set_errno(syscall(SYS_WAIT, (long)status, 0, 0, 0));
}

    /* open：path 只读打开 initramfs 条目；flags 含 O_WRONLY → EROFS */
int open(const char *path, int flags) {
    return (int)set_errno(syscall(SYS_OPEN, (long)path, (long)flags, 0, 0));
}

    /* read：从 fd 读最多 count 字节，返回字节数；0 表示文件尾 */
long read(int fd, void *buf, size_t count) {
    return set_errno(syscall(SYS_READ, (long)fd, (long)buf, (long)count, 0));
}

    /* close：释放 fd；再次关闭同一个 fd 会得到 EBADF */
int close(int fd) {
    return (int)set_errno(syscall(SYS_CLOSE, (long)fd, 0, 0, 0));
}

    /* lseek：按 whence 调整读偏移；字符设备返回 ESPIPE */
long lseek(int fd, long offset, int whence) {
    return set_errno(syscall(SYS_LSEEK, (long)fd, offset, (long)whence, 0));
}

    /* fstat：把内核 struct kstat 拷进用户 struct stat */
int fstat(int fd, struct stat *st) {
    return (int)set_errno(syscall(SYS_FSTAT, (long)fd, (long)st, 0, 0));
}

    /* isatty：先 fstat，再看类型位是否为字符设备（不匹配返回 0） */
int isatty(int fd) {
    struct stat st;
    if (fstat(fd, &st) < 0) return 0;
    return (st.st_mode & S_IFMT) == S_IFCHR;
}

    /* signal：安装 handler，并把本程序内的 sigreturn trampoline 地址一并交给内核。
       内核递达时会把 handler 的返回地址设为 tramp，handler 返回即触发 sigreturn。 */
extern void __sigreturn_trampoline(void);

sighandler_t signal(int sig, sighandler_t handler) {
    long r = syscall(SYS_SIGNAL, (long)sig, (long)handler,
                     (long)__sigreturn_trampoline, 0);
    if (r < 0) { errno = (int)(-r); return SIG_ERR; }
    return (sighandler_t)r;         /* 返回旧 handler */
}

    /* kill：给 pid 发信号；目标不存在时 errno=ESRCH(3) */
int kill(int pid, int sig) {
    return (int)set_errno(syscall(SYS_KILL, (long)pid, (long)sig, 0, 0));
}

    /* raise：给自己发信号，等价 kill(getpid(), sig) */
int raise(int sig) {
    return kill(getpid(), sig);
}

    /* sigprocmask：how = BLOCK/UNBLOCK/SETMASK；成功返回旧 mask（非负） */
long sigprocmask(int how, unsigned long mask) {
    return set_errno(syscall(SYS_SIGPROCMASK, (long)how, (long)mask, 0, 0));
}

    /* exit：永不返回。内核会置 ZOMBIE 并调度走，等父进程 wait 回收。 */
void exit(int status) {
    syscall(SYS_EXIT, (long)status, 0, 0, 0);
    for (;;) {}   /* 理论上到不了；防止内核 bug 时继续往下跑 */
}

    /* abort：本阶段没有信号，约定用退出码 134 表示异常终止（128+SIGABRT）。 */
void abort(void) {
    exit(134);
}
