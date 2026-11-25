    /* uart.c — PL011 串口驱动（QEMU virt 固定在 0x09000000） */
    /* 教学要点：MMIO（内存映射 I/O）—— 读写特定物理地址就是在操作硬件 */

#define UART0_BASE 0x09000000UL
#define UART0_DR  (*(volatile unsigned int *)(UART0_BASE + 0x00))  /* 数据寄存器 */
#define UART0_FR  (*(volatile unsigned int *)(UART0_BASE + 0x18))  /* 标志寄存器 */

#include "spinlock.h"
static spinlock_t uart_lock = SPINLOCK_INIT;   /* 多核下串口写入互斥 */

    /* 发送一个字符：先轮询标志寄存器，等发送 FIFO 有空位再写 */
    /* FR bit5 = TXFF（发送 FIFO 满），1=满 需等待，0=有空位可写入 */
void uart_putchar(char c) {
    unsigned long flags;
    spin_lock_irqsave(&uart_lock, flags);
    while (UART0_FR & (1u << 5)) { /* 忙等 TX FIFO 有空位 */ }
    UART0_DR = (unsigned int)c;
    spin_unlock_irqrestore(&uart_lock, flags);
}

    /* 发送字符串（辅助函数） */
void uart_puts(const char *s) {
    while (*s) uart_putchar(*s++);
}

    /* 接收一个字符：等接收 FIFO 非空（FR bit4 = RXFE，1 表示空），再读数据寄存器。
       Phase 8 的 console read 用它实现 fd0 的输入语义。 */
char uart_getchar(void) {
    while (UART0_FR & (1u << 4)) { /* 轮询等待输入 */ }
    return (char)(UART0_DR & 0xFF);   /* 低 8 位即字符 */
}