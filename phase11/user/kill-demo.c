    /* user/kill-demo.c — 演示：父进程用 kill 给子进程发 SIGUSR1
       子进程安装 handler 后忙等；父进程等到子进程装好 handler 再 kill；
       信号在时钟中断返回 EL0 的递达点被处理，子进程打印后正常 exit。 */
#include "mini.h"

static volatile int got;

static void on_usr1(int sig) {
    got++;
    printf("[kill-demo] child handler got signal %d\n", sig);
}

int main(int argc, char *argv[]) {
    (void)argc; (void)argv;

    /* 错误参数：不存在的 pid → -1/ESRCH(3)；非法信号号 → -1/EINVAL(22) */
    int bad_pid = kill(99999, SIGUSR1);
    printf("[kill-demo] kill(99999) -> %d errno=%d (expect -1/3)\n", bad_pid, errno);
    int bad_sig = kill(getpid(), 999);
    printf("[kill-demo] kill(sig=999) -> %d errno=%d (expect -1/22)\n", bad_sig, errno);

    long pid = fork();
    if (pid == 0) {
        /* ---- 子进程 ---- */
        signal(SIGUSR1, on_usr1);
        printf("[kill-demo] child pid=%d waiting for SIGUSR1\n", getpid());
        while (!got) { /* 用户态忙等：靠时钟 IRQ 返回点递达信号 */ }
        printf("[kill-demo] child exiting after got=%d\n", (int)got);
        exit(0);
    }

    /* ---- 父进程 ---- */
    printf("[kill-demo] parent pid=%d will kill child %d\n", getpid(), (int)pid);
    for (volatile long i = 0; i < 60000000; i++) {}   /* 等子进程装好 handler */
    int r = kill((int)pid, SIGUSR1);
    printf("[kill-demo] kill(child,SIGUSR1) -> %d\n", r);

    int st = 0;
    int reaped = wait(&st);
    printf("[kill-demo] parent reaped pid=%d status=%d\n", reaped, st);

    for (;;) {
        for (volatile long i = 0; i < 50000000; i++) {}
        printf("[kill-demo] parent alive pid=%d\n", getpid());
    }
    return 0;
}
