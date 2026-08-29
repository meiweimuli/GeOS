    /* user/crash.c — 演示程序 2：故意解引用 NULL 触发 EL0 Data Abort，
       验证内核"杀进程不崩内核"（fault → 打印 PID/PC/FAR/EC → 回收 → 调度走） */
#include "geos.h"

int main(int argc, char *argv[]) {
    (void)argc; (void)argv;
    long pid = geos_syscall(SYS_GETPID, 0, 0, 0);
    geos_putstr("[crash] pid ");
    geos_putdec(pid);
    geos_putstr(" about to deref NULL...\n");
    volatile int *p = (volatile int *)0;
    *p = 42;   /* 写地址 0 → 该页未映射 → EL0 Data Abort（FAR=0）→ 内核杀进程 */
    geos_putstr("[crash] survived?!\n");   /* 不应执行到 */
    geos_syscall(SYS_EXIT, 1, 0, 0);
    return 0;
}
