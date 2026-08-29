    /* uart.c — PL011 串口驱动（QEMU virt 固定在 0x09000000） */
    /* 教学要点：MMIO（内存映射 I/O）—— 读写特定物理地址就是在操作硬件 */

#define UART0_BASE 0x09000000UL
#define UART0_DR  (*(volatile unsigned int *)(UART0_BASE + 0x00))  /* 数据寄存器 */
#define UART0_FR  (*(volatile unsigned int *)(UART0_BASE + 0x18))  /* 标志寄存器 */

    /* 发送一个字符：先轮询标志寄存器，等发送 FIFO 有空位再写 */
    /* FR bit5 = TXFF（发送 FIFO 满），1=满 需等待，0=有空位可写入 */
void uart_putchar(char c) {
    while (UART0_FR & (1u << 5)) { /* 忙等 */ }
    UART0_DR = (unsigned int)c;
}

    /* 发送字符串（辅助函数） */
void uart_puts(const char *s) {
    while (*s) uart_putchar(*s++);
}