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

    /* ---- errno 常量（Linux 值；内核以负值返回，用户侧取绝对值） ---- */
#define ENOENT  2    /* 无此文件/程序 */
#define EBADF   9    /* 非法文件描述符 */
#define ECHILD  10   /* 没有子进程 */
#define ENOMEM  12   /* 内存不足 */
#define EFAULT  14   /* 非法地址（坏指针） */
#define EINVAL  22   /* 非法参数 */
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
