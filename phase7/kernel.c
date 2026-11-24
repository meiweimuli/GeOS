    /* kernel.c — GeOS Phase 7：最小 C 库（libmini）用户程序演示
      Phase 7 内核沿用 Phase 6 的异常/进程地基，改动仅在"启动哪些演示程序"。 */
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
#include "user_elf.h"

    /* 同步异常统一入口（common_sync_el1 与 common_sync_el0 都会调进来）。
      Phase 6 关键改动：不再"一遇到非 SVC 异常就 while(1) 死机"，
      而是按 (EC, SPSR_EL1.M[3:2]) 区分用户/内核 fault：
        - SVC（EC 0x15）→ 系统调用分发
        - 用户同步 abort（EC 0x20/0x21/0x24/0x25 且 SPSR.M 为 EL0）→ 杀进程
        - 其余（内核态 fault）→ 打印诊断并停机（保持 Phase 5 行为） */
void handle_exception(struct pt_regs *regs, int type) {
    (void)type;
    unsigned long esr; __asm__ volatile("mrs %0, esr_el1" : "=r"(esr));
    unsigned long ec = (esr >> 26) & 0x3F;   /* 取 ESR 异常类编码 */
    unsigned long far; __asm__ volatile("mrs %0, far_el1" : "=r"(far));
    /* SPSR_EL1 的 M[3:0]：0b0000=EL0t，0b0100=EL1t，0b0101=EL1h。
       M[3:2]==0 即来自用户态（EL0）。 */
    int from_el0 = ((regs->pstate & 0xF) == 0);

    if (ec == 0x15) { handle_syscall(regs); return; }   /* 0x15=SVC，走系统调用分发 */

    if (from_el0 && (ec == 0x20 || ec == 0x21 || ec == 0x24 || ec == 0x25)) {
        /* 用户态同步 abort：打印现场（PID/PC/FAR/EC）并杀进程，不拖垮内核 */
        kill_current_process(regs, ec, far);
        return;   /* 不返回：进程已被回收并调度走 */
    }

    /* 内核态 fault（或其它 EL0 异常类）：保持 Phase 5 的打印 + 停机诊断 */
    kprintf("!!! Exception EC=0x%x PC=0x%x FAR=0x%x !!!\n", (int)ec, regs->pc, far);
    while (1) {}
}

    /* 供用户程序使用的系统调用封装已下移到用户侧 libmini（user/mini_syscall.*）：
       内核不再提供用户可调用的 raw_syscall；用户程序一律经 libc wrapper 进入 SVC。 */

void kernel_main(unsigned long dtb) {
    kprintf("Hello GeOS Phase 7!\n");
    unsigned long b = 0, s = 0;
    if (dtb_get_memory(dtb, &b, &s) != 0) { b = 0x40000000; s = 128<<20; }
    mm_init(b, s);
    mmu_init();
    heap_init();
    gic_init();
    proc_init();

    /* 创建六个用户进程（演示用，PID 从 1 起），全部由 libmini 编译：
       - hello：printf + argv + strlen，周期心跳
       - args：启动参数 + strcmp/strncmp/memmove 自检
       - malloc-test：malloc/free/calloc/realloc 反复验证
       - crash：故意解引用 NULL，触发用户 fault → 被内核杀掉（其余进程继续）
       - float×2：两个不同种子的浮点任务，轮转验证 FP 现场不串 */
    static const char *hello_argv[]  = {"hello", "libmini", 0};
    static const char *args_argv[]   = {"args", "alpha", "beta", 0};
    static const char *malloc_argv[] = {"malloc-test", 0};
    static const char *crash_argv[]  = {"crash", 0};
    static const char *float1_argv[] = {"float", "1", 0};
    static const char *float2_argv[] = {"float", "2", 0};
    thread_create_user(prog_hello, prog_hello_len, hello_argv);
    thread_create_user(prog_args, prog_args_len, args_argv);
    thread_create_user(prog_malloc_test, prog_malloc_test_len, malloc_argv);
    thread_create_user(prog_crash, prog_crash_len, crash_argv);
    thread_create_user(prog_float, prog_float_len, float1_argv);
    thread_create_user(prog_float, prog_float_len, float2_argv);
    kprintf("libmini demo processes created\n");

    timer_init(100);
    irq_enable();
    kprintf("minimal libc ready\n");

    while (1) {
        /* 内核 idle */
        __asm__ volatile("wfe");
    }
}
