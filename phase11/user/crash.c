    /* user/crash.c — 演示 4：故意解引用 NULL，验证内核"杀进程不崩内核"
       预期：打印 PID 与提示后触发 EL0 Data Abort（FAR=0），内核回收该进程，
       其余演示进程继续运行。 */
#include "mini.h"

int main(int argc, char *argv[]) {
    (void)argc; (void)argv;
    printf("[crash] pid=%d about to deref NULL...\n", getpid());
    volatile int *p = (volatile int *)0;   /* 地址 0 在用户页表中未映射 */
    *p = 42;                               /* 写 → EL0 Data Abort（EC=0x24/0x25） */
    printf("[crash] survived?!\n");         /* 不应执行到 */
    return 1;
}
