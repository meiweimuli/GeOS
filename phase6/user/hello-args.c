    /* user/hello-args.c — 演示程序 1（init 进程）
       流程：打印 argc/argv → brk 堆测试 → EFAULT（坏指针 write）
       → ENOSYS（未知系统调用号）→ fork/wait → execve 自我重载 */
#include "geos.h"

int main(int argc, char *argv[]) {
    /* 0) 打印内核构造的启动参数（验证 build_user_stack 的 ABI 布局） */
    geos_putstr("[init] hello-args: argc=");
    geos_putdec(argc);
    geos_putstr("\n");
    for (int i = 0; i < argc; i++) {
        geos_putstr("  argv[");
        geos_putdec(i);
        geos_putstr("] = ");
        geos_putstr(argv[i]);
        geos_putstr("\n");
    }

    /* execve 自我重载后以 argv[1]="exec" 进入：打印后就循环，不再 exec */
    if (argc >= 2 && argv[1][0] == 'e') {
        for (;;) {
            geos_putstr("[init] Active (after exec)\n");
            for (volatile long i = 0; i < 800000; i++);
        }
    }

    /* 1) brk 演示：查询断点 → 增长一页 → 向堆写入 → 验证可读写 */
    long brk0 = geos_syscall(SYS_BRK, 0, 0, 0);
    long brk1 = geos_syscall(SYS_BRK, brk0 + 4096, 0, 0);
    geos_putstr("[init] brk 0x");
    geos_puthex((unsigned long)brk0);
    geos_putstr(" -> 0x");
    geos_puthex((unsigned long)brk1);
    geos_putstr("\n");
    volatile char *heap = (volatile char *)brk0;
    heap[0] = 'H'; heap[1] = 'i'; heap[2] = '!'; heap[3] = '\n';  /* 往堆里写 */
    geos_putstr("[init] heap write: ");
    geos_putchar(heap[0]); geos_putchar(heap[1]); geos_putchar(heap[2]);
    geos_putstr("\n");

    /* 2) EFAULT 演示：write 传一个未映射的坏指针，应返回 -14 而不崩内核 */
    long r = geos_syscall(SYS_WRITE, 1, 0xffff0000, 10);
    geos_putstr("[init] bad-ptr write -> ");
    geos_putdec(r);
    geos_putstr(" (expect -14)\n");

    /* 3) ENOSYS 演示：未知系统调用号 999，应返回 -38 */
    long r2 = geos_syscall(999, 0, 0, 0);
    geos_putstr("[init] unknown syscall -> ");
    geos_putdec(r2);
    geos_putstr(" (expect -38)\n");

    /* 4) fork + wait：子进程打印后正常退出（码 7），父进程收割 */
    long pid = geos_syscall(SYS_FORK, 0, 0, 0);
    if (pid == 0) {
        /* ---- 子进程 ---- */
        long mypid = geos_syscall(SYS_GETPID, 0, 0, 0);
        geos_putstr("[child] forked, pid=");
        geos_putdec(mypid);
        geos_putstr("\n");
        geos_syscall(SYS_EXIT, 7, 0, 0);   /* 退出码 7 */
    } else {
        /* ---- 父进程 ---- */
        long st = 0;
        long got = geos_syscall(SYS_WAIT, (long)&st, 0, 0);
        geos_putstr("[init] wait() -> pid ");
        geos_putdec(got);
        geos_putstr(", status ");
        geos_putdec(st);
        geos_putstr("\n");
    }

    /* 5) execve 演示：exec 自己，argv 换成 {"hello-args","exec"}
       （path 名字在内核端查嵌入镜像表；argv/envp 经 copy_from_user 拷入内核） */
    char name0[] = "hello-args";
    char name1[] = "exec";
    char *newargv[] = { name0, name1, 0 };
    long e = geos_syscall(SYS_EXECVE, (long)name0, (long)newargv, 0);
    geos_putstr("[init] exec failed rc=");
    geos_putdec(e);
    geos_putstr("\n");
    for (;;) {
        geos_putstr("[init] Active (exec failed)\n");
        for (volatile long i = 0; i < 800000; i++);
    }
    return 0;
}
