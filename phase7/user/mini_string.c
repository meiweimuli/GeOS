    /* user/mini_string.c — 最小 string.h 实现
      接口与标准 C 语义一致；全部自己实现（freestanding 无系统 libc）。
      优化不是目标：逐字节清晰实现，便于逐行讲解。 */
#include "mini.h"

    /* strlen：数到第一个 '\0'（不含），返回值不含结尾 NUL。 */
size_t strlen(const char *s) {
    size_t n = 0;
    while (s[n]) n++;   /* 逐字节扫描，遇到 NUL 停止 */
    return n;
}

    /* strcmp：按 unsigned char 比较。返回 <0/0/>0 表示 a<b/a==b/a>b。 */
int strcmp(const char *a, const char *b) {
    while (*a && *a == *b) { a++; b++; }   /* 相同且未到结尾就继续 */
    return (int)(unsigned char)*a - (int)(unsigned char)*b;  /* 第一处不同（或 NUL） */
}

    /* strncmp：最多比较 n 字节；n 用尽即视为相等。 */
int strncmp(const char *a, const char *b, size_t n) {
    while (n && *a && *a == *b) { a++; b++; n--; }  /* 每次消耗一个字节预算 */
    if (n == 0) return 0;                            /* 预算用完 → 相等 */
    return (int)(unsigned char)*a - (int)(unsigned char)*b;
}

    /* strcpy：把 src（含结尾 NUL）复制到 dst，返回 dst 首地址。 */
char *strcpy(char *dst, const char *src) {
    char *p = dst;              /* 记住返回值 */
    while ((*dst++ = *src++) != '\0') {}  /* 先赋值再判断，NUL 也会被复制 */
    return p;
}

    /* memcpy：不处理重叠区域（标准语义要求 src/dst 不重叠）。 */
void *memcpy(void *dst, const void *src, size_t n) {
    unsigned char *d = (unsigned char *)dst;
    const unsigned char *s = (const unsigned char *)src;
    for (size_t i = 0; i < n; i++) d[i] = s[i];   /* 正向逐字节复制 */
    return dst;
}

    /* memset：把 n 字节都写成 c 的低 8 位。 */
void *memset(void *dst, int c, size_t n) {
    unsigned char *d = (unsigned char *)dst;
    for (size_t i = 0; i < n; i++) d[i] = (unsigned char)c;
    return dst;
}

    /* memmove：允许重叠。判断方向后选择正向/反向复制，避免自我覆盖。 */
void *memmove(void *dst, const void *src, size_t n) {
    unsigned char *d = (unsigned char *)dst;
    const unsigned char *s = (const unsigned char *)src;
    if (d == s || n == 0) return dst;   /* 原地/空操作 */
    if (d < s) {
        for (size_t i = 0; i < n; i++) d[i] = s[i];      /* 目标在前：正向安全 */
    } else {
        for (size_t i = n; i > 0; i--) d[i - 1] = s[i - 1];  /* 目标在后：反向安全 */
    }
    return dst;
}
