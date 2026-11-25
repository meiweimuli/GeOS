    /* mini.h — GeOS Phase 7 最小 C 库（libmini）公共头
      用户程序只需 #include "mini.h"，即可使用 printf/malloc/strlen/exit 等。
      所有函数由本项目自己实现（不依赖任何系统库），逐行讲解见 phase7.md。 */
#ifndef MINI_H
#define MINI_H

    /* 标准类型：freestanding 下没有 <stddef.h> 的完整实现，自己给最小定义。
       size_t 用 unsigned long（AArch64 LP64：指针/长整型都是 64 位）。 */
typedef unsigned long size_t;
typedef long ssize_t;

    /* 变参：直接复用编译器内置的 <stdarg.h>（freestanding 也随 gcc 提供）。 */
#include <stdarg.h>

    /* ---- 系统调用号（与内核 syscall.h 保持一致，沿用 Linux AArch64 编号） ---- */
#define SYS_WRITE   64
#define SYS_EXIT    93
#define SYS_GETPID  172
#define SYS_BRK     214
#define SYS_FORK    220
#define SYS_EXECVE  221
#define SYS_WAIT    260
    /* Phase 8：文件 I/O */
#define SYS_OPEN    56
#define SYS_CLOSE   57
#define SYS_LSEEK   62
#define SYS_READ    63
#define SYS_FSTAT   80
    /* Phase 9：信号 */
#define SYS_KILL        129
#define SYS_SIGNAL      134
#define SYS_SIGPROCMASK 135
#define SYS_SIGRETURN   139

    /* 信号号（与内核 signal.h 一致） */
#define SIGHUP   1
#define SIGINT   2
#define SIGILL   4
#define SIGFPE   8
#define SIGKILL  9
#define SIGUSR1  10
#define SIGSEGV  11
#define SIGUSR2  12
#define SIGTERM  15
#define SIGCONT  18
#define SIGSTOP  19

#define SIG_DFL  0UL
#define SIG_IGN  1UL
#define SIG_ERR  ((sighandler_t)-1)

#define SIG_BLOCK   0
#define SIG_UNBLOCK 1
#define SIG_SETMASK 2

    /* open flags / lseek whence（与内核 vfs.h 一致） */
#define O_RDONLY 0
#define O_WRONLY 1
#define SEEK_SET 0
#define SEEK_CUR 1
#define SEEK_END 2

    /* ---- errno 常量（Linux 值；内核以负值返回，用户侧取绝对值） ---- */
#define ENOENT  2    /* 无此文件/程序 */
#define EBADF   9    /* 非法文件描述符 */
#define ECHILD  10   /* 没有子进程 */
#define ENOMEM  12   /* 内存不足 */
#define EFAULT  14   /* 非法地址（坏指针） */
#define EINVAL  22   /* 非法参数 */
#define EMFILE  24   /* 打开的文件过多 */
#define ESPIPE  29   /* 不可寻址 */
#define EROFS   30   /* 只读文件系统 */
#define ENOSYS  38   /* 系统调用未实现 */

    /* 全局 errno：由 mini_syscall.c 定义，启动时位于 .bss，crt0 负责清零 */
extern int errno;

    /* ---- 系统调用层（mini_syscall.S 提供裸 svc，mini_syscall.c 提供带 errno 的 wrapper） ---- */
long syscall(long n, long a0, long a1, long a2, long a3);
long write(int fd, const void *buf, size_t count);
void *brk(void *addr);
int getpid(void);
int fork(void);
int execve(const char *path, char *const argv[], char *const envp[]);
int wait(int *status);
void exit(int status) __attribute__((noreturn));
void abort(void) __attribute__((noreturn));

    /* ---- 文件 I/O（Phase 8；struct stat 与内核 struct kstat 布局一致） ---- */
struct stat {
    unsigned long st_mode;   /* 类型 + 权限：S_IFCHR/S_IFREG */
    unsigned long st_size;   /* 常规文件字节数 */
};
#define S_IFMT  0170000UL
#define S_IFCHR 0020000UL
#define S_IFREG 0100000UL

int open(const char *path, int flags);
long read(int fd, void *buf, size_t count);
int close(int fd);
long lseek(int fd, long offset, int whence);
int fstat(int fd, struct stat *st);
int isatty(int fd);   /* fstat 后判断字符设备；stdout=fd1 为 tty */

    /* ---- 信号（Phase 9） ---- */
typedef void (*sighandler_t)(int);
sighandler_t signal(int sig, sighandler_t handler);   /* 安装/清除 handler */
int kill(int pid, int sig);                            /* 给进程发信号 */
int raise(int sig);                                    /* 给自己发：kill(getpid(), sig) */
long sigprocmask(int how, unsigned long mask);         /* 返回旧 mask（失败 -1） */

    /* ---- string.h（mini_string.c） ---- */
size_t strlen(const char *s);
int strcmp(const char *a, const char *b);
int strncmp(const char *a, const char *b, size_t n);
char *strcpy(char *dst, const char *src);
void *memcpy(void *dst, const void *src, size_t n);
void *memset(void *dst, int c, size_t n);
void *memmove(void *dst, const void *src, size_t n);

    /* ---- stdio 最小实现（mini_stdio.c）：无缓冲，直接 write(1, ...) ---- */
int putchar(int c);
int puts(const char *s);
int printf(const char *fmt, ...);
int snprintf(char *buf, size_t cap, const char *fmt, ...);
int vsnprintf(char *buf, size_t cap, const char *fmt, va_list ap);

    /* ---- stdlib 最小实现（mini_stdlib.c）：malloc 基于 brk 空闲链表 ---- */
void *malloc(size_t size);
void free(void *ptr);
void *calloc(size_t nmemb, size_t size);
void *realloc(void *ptr, size_t size);
int atoi(const char *s);

#endif
