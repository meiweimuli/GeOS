    /* kernel.c — GeOS Phase 5：进程模型演示 */
#include "kprintf.h"
#include "dtb.h"
#include "mm.h"
#include "heap.h"
#include "gic.h"
#include "timer.h"
#include "irq.h"
#include "proc.h"
#include "syscall.h"
#include "pt_regs.h"

void handle_exception(struct pt_regs *regs, int type) {
    (void)type;
    unsigned long esr; __asm__ volatile("mrs %0, esr_el1" : "=r"(esr));
    unsigned long ec = (esr >> 26) & 0x3F;   /* 取 ESR 异常类编码 */
    if (ec == 0x15) { handle_syscall(regs); return; }   /* 0x15=SVC，走系统调用分发 */
    unsigned long far; __asm__ volatile("mrs %0, far_el1" : "=r"(far));
    kprintf("!!! Exception EC=0x%x PC=0x%x FAR=0x%x !!!\n", (int)ec, regs->pc, far);
    while (1) {}   /* 非 SVC 异常：打印后停机 */
}

    /* 只声明、不在此定义：定义必须放在 init_user 之后（原因见定义处注释）。
       若定义在 init_user 之前，-O0 不内联时 `bl raw_syscall` 是向回跳，
       复制到用户页后会落到 0x3fffd0（未映射）触发 prefetch abort。 */
static long raw_syscall(long n, long a0, long a1, long a2);

    /* 运行于 EL0 的 Init 进程（PID 1）。
   教学技巧：字符串在栈上逐字节构造（不用 .rodata 字符串字面量），
   因为用户代码页是逐字节从函数体复制到 0x400000 的——若引用 .rodata 里的
   字符串，复制后地址会落到未映射区而 fault */
void init_user(void) {
    char m1[20]; m1[0]='[';m1[1]='I';m1[2]='n';m1[3]='i';m1[4]='t';m1[5]=']';m1[6]=' ';m1[7]='H';m1[8]='e';m1[9]='l';m1[10]='l';m1[11]='o';m1[12]=',';m1[13]=' ';m1[14]='P';m1[15]='I';m1[16]='D';m1[17]=' ';m1[18]='1';m1[19]='\n';   /* "[Init] Hello, PID 1\n" */
    raw_syscall(SYS_WRITE, 1, (long)m1, 20);
    long pid = raw_syscall(SYS_FORK, 0, 0, 0);   /* fork：父返回子 PID，子返回 0 */
    if (pid == 0) {
        /* ---- 子进程 ---- */
        char m2[20]; m2[0]='[';m2[1]='C';m2[2]='h';m2[3]='i';m2[4]='l';m2[5]='d';m2[6]=']';m2[7]=' ';m2[8]='b';m2[9]='e';m2[10]='f';m2[11]='o';m2[12]='r';m2[13]='e';m2[14]=' ';m2[15]='e';m2[16]='x';m2[17]='e';m2[18]='c';m2[19]='\n';   /* "[Child] before exec\n" */
        raw_syscall(SYS_WRITE, 1, (long)m2, 20);
        raw_syscall(SYS_EXEC, 0, 0, 0);          /* 夺舍：替换为 user_exec 程序 */
        char m3[20]; m3[0]='[';m3[1]='C';m3[2]='h';m3[3]='i';m3[4]='l';m3[5]='d';m3[6]=']';m3[7]=' ';m3[8]='e';m3[9]='x';m3[10]='e';m3[11]='c';m3[12]=' ';m3[13]='f';m3[14]='a';m3[15]='i';m3[16]='l';m3[17]='e';m3[18]='d';m3[19]='\n';   /* exec 失败才到这儿 */
        raw_syscall(SYS_WRITE, 1, (long)m3, 20);
        raw_syscall(SYS_EXIT, 1, 0, 0);
    } else {
        /* ---- 父进程（Init）---- */
        int status = 0;
        raw_syscall(SYS_WAIT, (long)&status, 0, 0);   /* 等待子进程退出 */
        char m4[20]; m4[0]='[';m4[1]='I';m4[2]='n';m4[3]='i';m4[4]='t';m4[5]=']';m4[6]=' ';m4[7]='r';m4[8]='e';m4[9]='a';m4[10]='p';m4[11]='e';m4[12]='d';m4[13]=' ';m4[14]='c';m4[15]='h';m4[16]='i';m4[17]='l';m4[18]='d';m4[19]='\n';   /* "[Init] reaped child\n" */
        raw_syscall(SYS_WRITE, 1, (long)m4, 20);
        while (1) {
            char m5[14]; m5[0]='[';m5[1]='I';m5[2]='n';m5[3]='i';m5[4]='t';m5[5]=']';m5[6]=' ';m5[7]='A';m5[8]='c';m5[9]='t';m5[10]='i';m5[11]='v';m5[12]='e';m5[13]='\n';   /* "[Init] Active\n" */
            raw_syscall(SYS_WRITE, 1, (long)m5, 14);
            for (volatile long i = 0; i < 800000; i++);   /* 忙等让出 CPU 节奏 */
        }
    }
}

    /* raw_syscall 必须紧跟在 init_user 之后定义：
       thread_create_user 把 init_user 起始的 4KB 原样复制到用户页 0x400000，
       用户态执行 init_user 里的 `bl raw_syscall` 时，目标也必须落在这一页内；
       源码相邻 → .text 相邻 → 相对分支偏移保持不变，复制后仍能命中。
       （-O2 时该函数会被内联，掩盖了这一布局依赖；-O0 必须靠顺序保证。） */
static long raw_syscall(long n, long a0, long a1, long a2) {
    register long x8 asm("x8") = n;      /* x8：AArch64 syscall 号约定（同 Linux） */
    register long x0 asm("x0") = a0;     /* x0~x2：前三个系统调用参数 */
    register long x1 asm("x1") = a1;
    register long x2 asm("x2") = a2;
    asm volatile("svc #0" : "+r"(x0) : "r"(x8), "r"(x1), "r"(x2) : "memory");  /* 陷入 EL1，返回时 x0=结果 */
    return x0;                           /* 负值为 -errno（phase5 约定） */
}

void kernel_main(unsigned long dtb) {
    kprintf("Hello GeOS Phase 5!\n");
    unsigned long b = 0, s = 0;
    if (dtb_get_memory(dtb, &b, &s) != 0) { b = 0x40000000; s = 128<<20; }
    mm_init(b, s);
    mmu_init();
    heap_init();
    gic_init();
    proc_init();

    thread_create_user(init_user);
    kprintf("init user created\n");

    timer_init(100);
    irq_enable();
    kprintf("fork/exec/wait ready\n");

    while (1) {
        /* 内核 idle */
        __asm__ volatile("wfe");
    }
}