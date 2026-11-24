#pragma once
    /* uart.h — PL011 串口驱动头文件 */

void uart_putchar(char c);
void uart_puts(const char *s);
char uart_getchar(void);   /* Phase 8：阻塞读一个输入字符（console read 用） */