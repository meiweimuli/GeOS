    /* user/cow-demo.c — 演示写时复制 fork
       父子在 fork 后共享同一份数据页（只读 + PTE_COW）；谁先写，谁触发缺页，
       内核给谁分配私有副本。最终两边看到各自的值，互不影响。
       COW/共享页统计由内核 [cow]/[pf] 日志打印（free_pages 变化可对照）。 */
#include "mini.h"

static volatile int shared_val = 123;   /* 位于 .data 页，fork 后 COW 共享 */
static volatile int child_seen;

int main(int argc, char *argv[]) {
    (void)argc; (void)argv;

    printf("[cow-demo] pid=%d before fork: shared_val=%d\n", getpid(), shared_val);

    long pid = fork();
    if (pid == 0) {
        /* ---- 子进程 ---- */
        child_seen = shared_val;                  /* 只读：仍是共享页，不触发 COW */
        printf("[cow-demo] child pid=%d read shared_val=%d\n", getpid(), child_seen);
        shared_val = 222;                         /* 写：触发 COW，子进程拿私有页 */
        printf("[cow-demo] child wrote shared_val=%d\n", shared_val);
        for (volatile long i = 0; i < 2000000; i++) {}
        printf("[cow-demo] child recheck shared_val=%d (expect 222)\n", shared_val);
        exit(0);
    }

    /* ---- 父进程 ---- */
    shared_val = 111;                             /* 写：父进程也触发自己的 COW */
    printf("[cow-demo] parent wrote shared_val=%d\n", shared_val);
    int st = 0;
    wait(&st);
    printf("[cow-demo] parent after child exit shared_val=%d (expect 111)\n", shared_val);

    for (;;) {
        for (volatile long i = 0; i < 50000000; i++) {}
        printf("[cow-demo] parent alive pid=%d shared_val=%d\n", getpid(), shared_val);
    }
    return 0;
}
