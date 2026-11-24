    /* user/mask-demo.c — 演示：屏蔽 / 挂起 / 解除 / 递达
       1) 装 SIGUSR1 handler；2) 屏蔽 SIGUSR1；3) kill 自己 → 信号保持 pending；
       4) 忙等一会儿仍不递达；5) 解除屏蔽 → 返回用户态前立刻递达 handler。 */
#include "mini.h"

static volatile int got;

static void on_usr1(int sig) {
    got++;
    printf("[mask-demo] handler: delivered signal %d\n", sig);
}

int main(int argc, char *argv[]) {
    (void)argc; (void)argv;

    signal(SIGUSR1, on_usr1);

    unsigned long bit = 1UL << SIGUSR1;
    long old = sigprocmask(SIG_BLOCK, bit);
    printf("[mask-demo] pid=%d blocked SIGUSR1 (old mask=0x%x)\n",
           getpid(), (unsigned)old);

    raise(SIGUSR1);                       /* pending |= SIGUSR1，但被 mask 挡住 */
    printf("[mask-demo] sent SIGUSR1 while masked; got=%d (expect 0)\n", (int)got);

    for (volatile long i = 0; i < 30000000; i++) {}   /* 忙等验证：仍不递达 */
    printf("[mask-demo] still masked; got=%d (expect 0)\n", (int)got);

    sigprocmask(SIG_UNBLOCK, bit);        /* 解除后，syscall 返回 EL0 前递达 */
    printf("[mask-demo] unblocked; got=%d (expect 1)\n", (int)got);

    for (;;) {
        for (volatile long i = 0; i < 50000000; i++) {}
        printf("[mask-demo] alive pid=%d got=%d\n", getpid(), (int)got);
    }
    return 0;
}
