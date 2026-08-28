/* 最基础的 ARM64 裸机内核：只通过串口打印两行字。
 * 注意：这是 Phase 0 之前的"原点"版本——故意保留它的简单与隐患，
 * 以便对照学习 Phase 0 改了什么、为什么改。
 * 此处不依赖任何标准库（-ffreestanding -nostdlib）。 */

/* QEMU virt 主板上，PL011 串口芯片的物理基地址 */
#define UART0_BASE 0x09000000

/* 串口数据寄存器（Data Register）映射在基地址偏移 0 处。
 * volatile 告诉编译器：这是硬件寄存器，每次写入都必须真实发生，
 * 绝不能被优化掉。 */
#define UART0_DR (*(volatile unsigned int *)(UART0_BASE))

/* 向串口发送单个字符（最朴素的"暴力写"） */
void uart_putchar(char c) {
    UART0_DR = c;   /* 直接把字符写进数据寄存器 */
}

/* 向串口发送字符串 */
void uart_print(const char *str) {
    while (*str != '\0') {
        uart_putchar(*str);
        str++;
    }
}

void kernel_main(void) {
    uart_print("Hello ARM64 Bare-Metal!\n");
    uart_print("Look, no magic memory, just standard pointers.\n");
}
