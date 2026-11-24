    /* user/mini_stdio.c — 最小 stdio：无缓冲，格式化后直接 write(1, ...)
      支持子集（D4 决策）：%d %u %x %p %s %c %% ，以及宽度（含 '-' 左对齐、'0' 补零）。
      不做输出缓冲 / FILE / fstat——那属于 P8（VFS）之后的事。 */
#include "mini.h"

    /* 输出游标：buf 可为 NULL（只计数）；len 记录"本应写出"的长度（snprintf 返回值语义）。 */
struct out {
    char  *buf;
    size_t cap;
    size_t len;
};

    /* 写一个字符：只有仍有空位（cap-1 给结尾 NUL）时才真正落盘，但 len 总是 +1。 */
static void out_ch(struct out *o, char c) {
    if (o->cap > 0 && o->len + 1 < o->cap) o->buf[o->len] = c;
    o->len++;
}

    /* 重复写同一个字符 count 次（用于宽度填充：空格或 '0'）。 */
static void out_repeat(struct out *o, char c, size_t count) {
    for (size_t i = 0; i < count; i++) out_ch(o, c);
}

    /* 输出一个无符号数（base=10 或 16），带符号/前缀/宽度/对齐处理。
       neg=1 表示负数（只有 %d 会用到）；prefix 可为 ""、"0x"。
       数字先逆序进栈上小缓冲，再按最终顺序输出。 */
static void out_num(struct out *o, unsigned long val, unsigned base,
                    int neg, const char *prefix,
                    size_t width, int left, int zero) {
    char tmp[32];                    /* 64 位二进制最多 64 位，base16 最多 16 位，32 足够 */
    int  n = 0;
    const char *digits = "0123456789abcdef";
    if (val == 0) tmp[n++] = '0';    /* 0 也要输出一位 '0' */
    while (val) {                    /* 取低位→高位，所以 tmp 里是逆序 */
        tmp[n++] = digits[val % base];
        val /= base;
    }
    size_t plen = 0;                 /* 前缀长度（"0x" = 2，否则 0） */
    while (prefix[plen]) plen++;
    size_t total = (neg ? 1 : 0) + plen + (size_t)n;  /* 本段实际字符数 */

    if (!left && !zero) {             /* 右对齐且不补零：先补左边空格 */
        out_repeat(o, ' ', width > total ? width - total : 0);
    }
    if (neg) out_ch(o, '-');         /* 负号最先 */
    for (size_t i = 0; i < plen; i++) out_ch(o, prefix[i]);  /* 前缀 "0x" */
    if (zero && !left && width > total) out_repeat(o, '0', width - total);  /* 符号后再补零 */
    for (int i = n - 1; i >= 0; i--) out_ch(o, tmp[i]);      /* 数字高位→低位 */
    if (left) out_repeat(o, ' ', width > total ? width - total : 0);  /* 左对齐：补右边 */
}

    /* vsnprintf：核心格式化循环。返回"本应写出"的长度（不含结尾 NUL），
       实际写入最多 cap-1 字节并保证 NUL 结尾（cap>0 时）。 */
int vsnprintf(char *buf, size_t cap, const char *fmt, va_list ap) {
    struct out o = { buf, cap, 0 };

    for (const char *p = fmt; *p; p++) {
        if (*p != '%') {                 /* 普通字符原样输出 */
            out_ch(&o, *p);
            continue;
        }
        p++;                             /* 跳过 '%'，开始解析格式说明 */
        int left = 0, zero = 0;          /* '-' 左对齐；'0' 补零 */
        size_t width = 0;
        if (*p == '-') { left = 1; p++; }
        if (*p == '0') { zero = 1; p++; }
        while (*p >= '0' && *p <= '9') {  /* 宽度：连续十进制数字 */
            width = width * 10 + (size_t)(*p - '0');
            p++;
        }
        char spec = *p;                  /* 转换字符 */
        switch (spec) {
        case '%':
            out_ch(&o, '%');
            break;
        case 'c': {
            char c = (char)va_arg(ap, int);   /* 整型提升：char 实参按 int 取 */
            out_repeat(&o, ' ', (!left && width > 1) ? width - 1 : 0);
            out_ch(&o, c);
            out_repeat(&o, ' ', (left && width > 1) ? width - 1 : 0);
            break;
        }
        case 's': {
            const char *s = va_arg(ap, const char *);
            if (!s) s = "(null)";
            size_t n = strlen(s);
            out_repeat(&o, ' ', (!left && width > n) ? width - n : 0);
            for (size_t i = 0; i < n; i++) out_ch(&o, s[i]);
            out_repeat(&o, ' ', (left && width > n) ? width - n : 0);
            break;
        }
        case 'd': {                      /* 有符号十进制（int） */
            int v = va_arg(ap, int);
            unsigned long mag = (v < 0) ? (unsigned long)(-(long)v) : (unsigned long)v;
            out_num(&o, mag, 10, v < 0, "", width, left, zero);
            break;
        }
        case 'u': {                      /* 无符号十进制（unsigned int） */
            unsigned int v = va_arg(ap, unsigned int);
            out_num(&o, (unsigned long)v, 10, 0, "", width, left, zero);
            break;
        }
        case 'x': {                      /* 小写十六进制（unsigned int） */
            unsigned int v = va_arg(ap, unsigned int);
            out_num(&o, (unsigned long)v, 16, 0, "", width, left, zero);
            break;
        }
        case 'p': {                      /* 指针：固定 "0x" + 十六进制（unsigned long） */
            unsigned long v = (unsigned long)va_arg(ap, void *);
            out_num(&o, v, 16, 0, "0x", width, left, zero);
            break;
        }
        default:                         /* 未支持的转换：原样输出 '%' 与字符，便于发现 */
            out_ch(&o, '%');
            out_ch(&o, spec);
            break;
        }
    }

    if (o.cap > 0) {                     /* 保证 NUL 结尾（即使被截断） */
        size_t end = (o.len < o.cap) ? o.len : o.cap - 1;
        o.buf[end] = '\0';
    }
    return (int)o.len;                   /* 返回未截断的长度，符合 snprintf 语义 */
}

    /* snprintf：把可变参数转发给 vsnprintf。 */
int snprintf(char *buf, size_t cap, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, cap, fmt, ap);
    va_end(ap);
    return n;
}

    /* printf：先格式化到栈上缓冲，再一次性 write——无缓冲、无 FILE。
       缓冲区 512 字节；超长输出截断（演示程序足够）。 */
int printf(const char *fmt, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);

    size_t out = (n < 0) ? 0 : (size_t)n;
    if (out > sizeof(buf) - 1) out = sizeof(buf) - 1;   /* 只写实际落在缓冲里的字节 */
    if (out) write(1, buf, out);
    return n;
}

    /* putchar：写一个字符到 stdout，成功返回字符本身（EOF 语义本阶段不需要）。 */
int putchar(int c) {
    char ch = (char)c;
    write(1, &ch, 1);
    return c;
}

    /* puts：输出字符串并补一个换行；成功返回 0。 */
int puts(const char *s) {
    if (s) write(1, s, strlen(s));
    char nl = '\n';
    write(1, &nl, 1);
    return 0;
}
