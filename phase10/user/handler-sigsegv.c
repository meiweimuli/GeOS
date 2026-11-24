    /* user/handler-sigsegv.c — 演示：捕获 SIGSEGV 并继续运行
       内核把用户 fault 转成 SIGSEGV；递达时构造 sigframe 并让恢复点跳过故障指令，
       因此 handler 返回后进程从 *p=42 的下一条指令继续，而不是再次崩溃。 */
#include "mini.h"

static volatile int hits;

static void on_segv(int sig) {
    hits++;
    printf("[handler-sigsegv] caught signal %d (hit %d), resuming\n", sig, (int)hits);
}

int main(int argc, char *argv[]) {
    (void)argc; (void)argv;

    sighandler_t old = signal(SIGSEGV, on_segv);
    printf("[handler-sigsegv] pid=%d installed SIGSEGV handler (old=%u)\n",
           getpid(), (unsigned)(unsigned long)old);

    /* 不可捕获信号必须被拒绝：signal(SIGKILL, ...) 返回 SIG_ERR */
    sighandler_t bad = signal(SIGKILL, on_segv);
    printf("[handler-sigsegv] signal(SIGKILL) rejected=%d (expect 1)\n", bad == SIG_ERR);

    printf("[handler-sigsegv] about to write NULL...\n");
    volatile int *p = (volatile int *)0;
    *p = 42;                                  /* EL0 Data Abort → 内核递达 SIGSEGV */
    printf("[handler-sigsegv] resumed after fault, hits=%d\n", (int)hits);

    for (;;) {                                /* 心跳，证明进程没有死 */
        printf("[handler-sigsegv] alive pid=%d hits=%d\n", getpid(), (int)hits);
        for (volatile long i = 0; i < 50000000; i++) {}
    }
    return 0;
}
