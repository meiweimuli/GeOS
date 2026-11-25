    /* user/float.c — 演示 5：EL0 浮点（不需要 -mgeneral-regs-only）
       两个不同种子的任务轮转，验证 CPACR_EL1 放行 EL0 FP、上下文切换保存/恢复
       FP 现场不串。printf 只用 %d，把 double 截断为整数部分展示。 */
#include "mini.h"

int main(int argc, char *argv[]) {
    int seed = 1;
    if (argc > 1) seed = atoi(argv[1]);          /* argv[1] 为种子，走 libc atoi */
    double acc = seed * 1.5 + 0.5;               /* 种子 1/2 → 初值 2.0/3.5 */
    printf("[float] pid=%d seed=%d acc0=%d\n", getpid(), seed, (int)acc);

    long iter = 0;
    for (;;) {
        acc = acc * 1.0000001 + 0.0000005;        /* 纯浮点运算，持续占用 FP 寄存器 */
        iter++;
        if ((iter % 3000000) == 0)
            printf("[float] iter=%d acc~%d\n", (int)iter, (int)acc);
    }
    return 0;
}
