    /* kprintf.c — 极简格式化打印（支持 %d %u %x %p %s %c %%） */
    /* 教学要点：可变参数（va_list）与格式串解析，Linux 的 printk 也是这个思路 */

#include <stdarg.h>
#include "uart.h"
#include "spinlock.h"

static spinlock_t print_lock = SPINLOCK_INIT;   /* 串行化整行输出 */

    /* 递归打印十进制 */
static void print_dec(unsigned long n) {
    if (n >= 10) print_dec(n / 10);
    uart_putchar((char)('0' + (n % 10)));
}

    /* 打印十六进制（不带 0x 前缀） */
static void print_hex(unsigned long n) {
    const char *d = "0123456789abcdef";
    char buf[16];
    int i = 0;
    if (n == 0) { uart_putchar('0'); return; }
    while (n) { buf[i++] = d[n & 0xf]; n >>= 4; }
    while (i--) uart_putchar(buf[i]);
}

void kprintf(const char *fmt, ...) {
    unsigned long flags;
    spin_lock_irqsave(&print_lock, flags);
    va_list ap;
    va_start(ap, fmt);
    for (; *fmt; fmt++) {
        if (*fmt != '%') { uart_putchar(*fmt); continue; }
        fmt++;
        switch (*fmt) {
            case 'd': {  /* 有符号 */
                long v = (long)va_arg(ap, int);
                if (v < 0) { uart_putchar('-'); v = -v; }
                print_dec((unsigned long)v); break;
            }
            case 'u': print_dec((unsigned long)va_arg(ap, unsigned int)); break;
            case 'x': case 'p': print_hex((unsigned long)va_arg(ap, unsigned long)); break;
            case 's': { const char *s = va_arg(ap, const char *); while (*s) uart_putchar(*s++); break; }
            case 'c': uart_putchar((char)va_arg(ap, int)); break;
            case '%': uart_putchar('%'); break;
            default:  uart_putchar('%'); uart_putchar(*fmt); break;
        }
    }
    va_end(ap);
    spin_unlock_irqrestore(&print_lock, flags);
}