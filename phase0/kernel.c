/* kernel.c — GeOS Phase 0 内核主程序
 * 功能：PL011 串口输出（按状态轮询）、kprintf 格式化输出、统一异常处理。
 * 说明：此处不依赖任何标准库（-ffreestanding -nostdlib）。 */

#include <stdarg.h>

/* ---------- PL011 串口（MMIO，内存映射 I/O） ---------- */
#define UART0_BASE 0x09000000UL
#define UART0_DR  (*(volatile unsigned int *)(UART0_BASE + 0x00))  /* 数据寄存器 */
#define UART0_FR  (*(volatile unsigned int *)(UART0_BASE + 0x18))  /* 标志寄存器 */

/* 发送单个字符
 * 在真正写入 DR 之前，必须轮询 FR 的 TXFF 位（bit5）：
 *   TXFF=1 表示发送 FIFO 已满，需空转等待；
 *   TXFF=0 表示 FIFO 有空位，可以写入。
 * 这正是 MMIO 设备"读状态 → 等条件 → 写数据"的标准范式。 */
void uart_putchar(char c) {
    while (UART0_FR & (1u << 5)) {   /* 等待发送 FIFO 非满 */
        /* spin：什么也不做，纯忙等 */
    }
    UART0_DR = (unsigned int)c;      /* FIFO 有空位，写入字符 */
}

/* ---------- kprintf：简单格式化输出 ---------- */

/* 把无符号长整数按十进制递归打印 */
static void print_dec(unsigned long n) {
    if (n >= 10) print_dec(n / 10);
    uart_putchar((char)('0' + (n % 10)));
}

/* 把无符号长整数按十六进制打印 */
static void print_hex(unsigned long n) {
    const char *digits = "0123456789abcdef";
    char buf[16];
    int i = 0;
    if (n == 0) { uart_putchar('0'); return; }
    while (n) { buf[i++] = digits[n & 0xf]; n >>= 4; }
    while (i--) uart_putchar(buf[i]);
}

/* 支持 %d %u %x %p %s %c 的格式输出。
 * 用 <stdarg.h> 的 va_list 处理可变参数（AArch64 下前 8 个参数在 x0-x7）。 */
void kprintf(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    for (; *fmt; fmt++) {
        if (*fmt != '%') {            /* 普通字符直接发送 */
            uart_putchar(*fmt);
            continue;
        }
        fmt++;                        /* 跳过 '%' */
        switch (*fmt) {
            case 'd': {               /* 有符号十进制 */
                long v = (long)va_arg(ap, int);
                if (v < 0) { uart_putchar('-'); v = -v; }
                print_dec((unsigned long)v);
                break;
            }
            case 'u':                 /* 无符号十进制 */
                print_dec((unsigned long)va_arg(ap, unsigned int));
                break;
            case 'x':                 /* 十六进制 */
            case 'p':                 /* 指针（同十六进制） */
                print_hex((unsigned long)va_arg(ap, unsigned long));
                break;
            case 's': {               /* 字符串 */
                const char *s = va_arg(ap, const char *);
                while (*s) uart_putchar(*s++);
                break;
            }
            case 'c':                 /* 单个字符 */
                uart_putchar((char)va_arg(ap, int));
                break;
            case '%':                 /* 连续两个 %% 打印一个 % */
                uart_putchar('%');
                break;
            default:                  /* 未知格式，原样回显 */
                uart_putchar('%');
                uart_putchar(*fmt);
                break;
        }
    }
    va_end(ap);
}

/* ---------- 异常现场结构（必须与 vectors.S 的栈布局一致） ---------- */
struct pt_regs {
    unsigned long x[31];   /* x0..x30，偏移 0..248 */
    unsigned long sp;      /* 进入异常时的 SP，偏移 248 */
    unsigned long pc;      /* ELR_EL1（返回地址），偏移 256 */
    unsigned long pstate;  /* SPSR_EL1（处理器状态），偏移 264 */
};                         /* 合计 272 = 34*8 字节 */

/* ESR_EL1.EC 解码：AArch64 正确值（ARM DDI 0487）
 * 之前错误版本误用了 AArch32 的 EC（例如把 SVC 错写成 0x11），
 * 此处已更正为 AArch64 规范。 */
static const char *decode_ec(unsigned long ec) {
    switch (ec) {
        case 0x00: return "Unknown";
        case 0x01: return "WFI/WFE";
        case 0x07: return "MCR/MRC (CP15)";
        case 0x0E: return "Illegal execution state";
        case 0x11: return "SVC (AArch32)";
        case 0x15: return "SVC (AArch64)";
        case 0x16: return "HVC (AArch64)";
        case 0x17: return "SMC (AArch64)";
        case 0x20: return "Instruction Abort (lower EL)";
        case 0x21: return "Instruction Abort (same EL)";
        case 0x24: return "Data Abort (lower EL)";
        case 0x25: return "Data Abort (same EL)";
        case 0x2F: return "SError";
        case 0x30: return "Breakpoint (lower EL)";
        case 0x31: return "Breakpoint (same EL)";
        case 0x32: return "Step (lower EL)";
        case 0x33: return "Step (same EL)";
        case 0x34: return "Watchpoint (lower EL)";
        case 0x35: return "Watchpoint (same EL)";
        case 0x3C: return "BRK";
        default:   return "Unknown EC";
    }
}

/* 统一异常处理：打印完整现场后永久停机 */
void handle_exception(struct pt_regs *regs, int type) {
    unsigned long esr, far;
    __asm__ volatile("mrs %0, esr_el1" : "=r"(esr));
    __asm__ volatile("mrs %0, far_el1" : "=r"(far));
    unsigned long ec  = (esr >> 26) & 0x3F;
    unsigned long iss = esr & 0x1FFFFFFUL;

    kprintf("\n!!! Kernel Exception !!!\n");
    kprintf("type = %d (vector slot)\n", type);
    kprintf("ESR  = 0x%x  EC=0x%x (%s) ISS=0x%x\n", esr, ec, decode_ec(ec), iss);
    kprintf("FAR  = 0x%x\n", far);
    kprintf("PC   = 0x%x\n", regs->pc);
    kprintf("SP   = 0x%x\n", regs->sp);
    kprintf("PSTATE = 0x%x\n", regs->pstate);
    for (int i = 0; i < 31; i++) {
        kprintf("x%d=0x%x%s", i, regs->x[i], (i % 4 == 3) ? "\n" : " ");
    }
    kprintf("\nSystem halted.\n");
    while (1) { /* 永远停在这里，等待人工查看 */ }
}

/* ---------- 主函数 ---------- */
void kernel_main(void) {
    kprintf("Hello ARM64 Bare-Metal!\n");
    kprintf("GeOS Phase 0: exception vectors + kprintf ready.\n");

    /* 演示：故意执行一条未定义指令（.word 0x00000000 = udf #0），
     * 触发同步异常，验证向量表确实生效——内核会打印现场而非静默卡死。
     * 这条异常会走向量表偏移 0x200 的入口（来自 EL1 / SP_EL1）。 */
    kprintf("About to trigger an undefined instruction...\n");
    __asm__ volatile (".word 0x00000000");

    /* 以下代码永远不会被执行到 */
    kprintf("This line should never print.\n");
}
