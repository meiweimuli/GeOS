    /* kernel.c — GeOS Phase 10：COW fork + demand paging
      Phase 10 沿用 P8/P9 的 VFS 与信号地基；本 phase 改内存子系统：
      物理页引用计数、fork 共享只读页、写缺页私有复制、ELF 按需加载。 */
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
#include "signal.h"
#include "initramfs.h"

    /* 同步异常统一入口（common_sync_el1 与 common_sync_el0 都会调进来）。
      Phase 9：用户同步 abort 不再直接杀进程，而是置 SIGSEGV pending 后返回；
      真正的递达/终止发生在 common_sync_el0 返回 EL0 前的 signal_deliver()。
        - SVC（EC 0x15）→ 系统调用分发
        - 用户同步 abort（EC 0x20/0x21/0x24/0x25 且 SPSR.M 为 EL0）→ 记 SIGSEGV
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
        /* Phase 10：先服务缺页（COW 私有复制 / demand paging 分配）。
           ESR.ISS.WnR = bit6（仅数据 abort 有意义）。解决后直接返回、不推进 pc，
           让 RESTORE_EL0 重放同一条指令；不能解决才落到 P9 的 SIGSEGV 路径。 */
        int write = ((ec == 0x24 || ec == 0x25) && (esr & (1UL << 6))) ? 1 : 0;
        if (handle_page_fault(regs, far, write)) return;

        kprintf("!!! User fault PID=%d PC=0x%x FAR=0x%x EC=0x%x -> signal %d\n",
                current->tid, (int)regs->pc, (int)far, (int)ec, SIGSEGV);
        signal_mark_fault(current, SIGSEGV);   /* 无 handler 时可恢复场景：跳过故障指令 */
        signal_raise(current, SIGSEGV);
        return;
    }

    /* 内核态 fault（或其它 EL0 异常类）：保持 Phase 5 的打印 + 停机诊断 */
    kprintf("!!! Exception EC=0x%x PC=0x%x FAR=0x%x !!!\n", (int)ec, regs->pc, far);
    while (1) {}
}

    /* 供用户程序使用的系统调用封装已下移到用户侧 libmini（user/mini_syscall.*）：
       内核不再提供用户可调用的 raw_syscall；用户程序一律经 libc wrapper 进入 SVC。 */

void kernel_main(unsigned long dtb) {
    kprintf("Hello GeOS Phase 10!\n");
    unsigned long b = 0, s = 0;
    if (dtb_get_memory(dtb, &b, &s) != 0) { b = 0x40000000; s = 128<<20; }
    mm_init(b, s);
    mmu_init();
    heap_init();
    gic_init();
    proc_init();

    /* 解析嵌入的 cpio 归档：把 /bin/ 下的程序与 /motd.txt 展开成 name→data 表，
       并打印条目（同时验证解析结果与 `cpio -t` 一致）。 */
    int nfiles = initramfs_init_embedded();
    if (nfiles < 0) {
        kprintf("initramfs: none (fallback to embedded programs)\n");
    } else {
        kprintf("initramfs: %d files\n", nfiles);
        for (int i = 0; i < initramfs_count(); i++) {
            const struct fs_entry *e = initramfs_get(i);
            kprintf("  [initramfs] /%s (%d bytes)\n", e->name, (int)e->len);
        }
    }

    /* 创建十一个用户进程（PID 从 1 起），程序一律按路径从 initramfs 加载：
       - hello/args/cat/ls/exec/crash/float×2：P8 VFS/exec/浮点演示（回归验证）
       - handler-sigsegv：安装 SIGSEGV handler，崩溃后打印并继续
       - kill-demo：父子进程 kill(SIGUSR1) 通知
       - mask-demo：屏蔽→发送→解除→递达 */
    static const char *hello_argv[]  = {"hello", "libmini", 0};
    static const char *args_argv[]   = {"args", "alpha", "beta", 0};
    static const char *cat_argv[]    = {"cat", "/motd.txt", 0};
    static const char *ls_argv[]     = {"ls", 0};
    static const char *exec_argv[]   = {"exec", 0};
    static const char *crash_argv[]  = {"crash", 0};
    static const char *float1_argv[] = {"float", "1", 0};
    static const char *float2_argv[] = {"float", "2", 0};
    static const char *segv_argv[]   = {"handler-sigsegv", 0};
    static const char *kill_argv[]   = {"kill-demo", 0};
    static const char *mask_argv[]   = {"mask-demo", 0};
    static const char *cow_argv[]    = {"cow-demo", 0};

    thread_create_user_path("/bin/hello", hello_argv);
    thread_create_user_path("/bin/args",  args_argv);
    thread_create_user_path("/bin/cat",   cat_argv);
    thread_create_user_path("/bin/ls",    ls_argv);
    thread_create_user_path("/bin/exec",  exec_argv);
    thread_create_user_path("/bin/crash", crash_argv);
    thread_create_user_path("/bin/float", float1_argv);
    thread_create_user_path("/bin/float", float2_argv);
    thread_create_user_path("/bin/handler-sigsegv", segv_argv);
    thread_create_user_path("/bin/kill-demo", kill_argv);
    thread_create_user_path("/bin/mask-demo", mask_argv);
    thread_create_user_path("/bin/cow-demo",  cow_argv);
    kprintf("COW/demand demo processes created\n");

    timer_init(100);
    irq_enable();
    kprintf("COW + demand paging ready\n");

    while (1) {
        /* 内核 idle */
        __asm__ volatile("wfe");
    }
}
