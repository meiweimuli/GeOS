#ifndef GEOS_USER_H
#define GEOS_USER_H

    /* user/geos.h — 用户程序公共头：系统调用封装 + 极简打印
       freestanding（无 libc），供三个演示程序共用。 */

    /* 系统调用号（与内核 syscall.h 一致） */
#define SYS_WRITE   64
#define SYS_EXIT    93
#define SYS_BRK     214
#define SYS_FORK    220
#define SYS_EXECVE  221
#define SYS_GETPID  172
#define SYS_WAIT    260

    /* 原始系统调用：x8=调用号，x0-x2=参数，返回值在 x0 */
static inline long geos_syscall(long n, long a0, long a1, long a2) {
    register long x8 asm("x8") = n;
    register long x0 asm("x0") = a0;
    register long x1 asm("x1") = a1;
    register long x2 asm("x2") = a2;
    asm volatile("svc #0" : "+r"(x0) : "r"(x8), "r"(x1), "r"(x2) : "memory");
    return x0;
}

    /* 写字符串（fd=1 stdout） */
static inline void geos_putstr(const char *s) {
    long n = 0;
    while (s[n]) n++;
    geos_syscall(SYS_WRITE, 1, (long)s, n);
}

static inline void geos_putchar(char c) {
    geos_syscall(SYS_WRITE, 1, (long)&c, 1);
}

    /* 打印十进制（负值带 '-' 号） */
static inline void geos_putdec(long v) {
    char buf[24];
    int i = 0;
    if (v == 0) { geos_putchar('0'); return; }
    if (v < 0) { geos_putchar('-'); v = -v; }
    while (v) { buf[i++] = '0' + (v % 10); v /= 10; }
    while (i) geos_putchar(buf[--i]);
}

    /* 打印十六进制（不带 0x 前缀） */
static inline void geos_puthex(unsigned long v) {
    const char *d = "0123456789abcdef";
    char buf[16];
    int i = 0;
    if (v == 0) { geos_putstr("0"); return; }
    while (v) { buf[i++] = d[v & 0xf]; v >>= 4; }
    while (i) geos_putchar(buf[--i]);
}

#endif
