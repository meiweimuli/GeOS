    /* user/float.c — 演示程序 3：浮点计算
       验证两件事：CPACR_EL1 放行 EL0 浮点（否则 FP 指令直接 Unknown EC trap）；
       cpu_switch_to 保存/恢复 FP 现场（两个不同种子的 float 任务轮转，结果不串） */
#include "geos.h"

    /* 极简十进制字符串转 int（argv[1] 是种子，无 libc） */
static int atoi_simple(const char *s) {
    int v = 0;
    for (int i = 0; s[i] >= '0' && s[i] <= '9'; i++) v = v * 10 + (s[i] - '0');
    return v;
}

int main(int argc, char *argv[]) {
    int seed = 1;
    if (argc > 1) seed = atoi_simple(argv[1]);
    double acc = seed * 1.5 + 0.5;   /* 浮点初始化：不同种子初值不同（2.0 / 3.5） */
    long pid = geos_syscall(SYS_GETPID, 0, 0, 0);
    geos_putstr("[float] pid ");
    geos_putdec(pid);
    geos_putstr(" seed ");
    geos_putdec(seed);
    geos_putstr(" acc0=");
    geos_putdec((int)acc);
    geos_putstr("\n");

    long iter = 0;
    for (;;) {
        acc = acc * 1.0000001 + 0.0000005;   /* 纯浮点运算，长时间占用 FP 寄存器 */
        iter++;
        if ((iter % 3000000) == 0) {          /* 每 300 万次迭代打印一次整数部分 */
            geos_putstr("[float] iter=");
            geos_putdec(iter);
            geos_putstr(" acc~");
            geos_putdec((int)acc);            /* double→int 需要 FCVT，验证 FPU 可用 */
            geos_putstr("\n");
        }
    }
    return 0;
}
