    /* smp.c — 次要核启动、PSCI CPU_ON、每核入口 */
#include "smp.h"
#include "kprintf.h"
#include "gic.h"
#include "timer.h"
#include "irq.h"
#include "proc.h"
#include "spinlock.h"
#include "uart.h"

extern unsigned long pg_l0[512];          /* 内核 identity 页表（mm.c） */
extern void exception_vectors(void);
extern void smp_secondary_entry_asm(void);

    /* 每核 16KB 内核栈，16 字节对齐（SP 必须对齐）。
       必须全局可见：PSCI 入口是一小段汇编，要在调用 C 之前用它设 sp。 */
unsigned long smp_stacks[NCPU][2048] __attribute__((aligned(16)));

    /* PSCI 入口 trampoline：核心刚被唤醒时 sp/MMU 都是未知状态，
       先按 mpidr.Aff0 选本核栈，再调 C 入口（C 函数序言会压栈）。 */
__asm__(
".section .text\n"
".global smp_secondary_entry_asm\n"
"smp_secondary_entry_asm:\n"
"    mov  x2, x0\n"                 /* 保存 PSCI context_id（目标 cpu） */
"    mrs  x3, CurrentEL\n"          /* 次核可能从 EL2 起步：先降到 EL1 */
"    cmp  x3, #0x8\n"
"    b.ne 1f\n"
"    mov  x3, #(1 << 31)\n"         /* HCR_EL2.RW=1：EL1 使用 AArch64 */
"    msr  hcr_el2, x3\n"
"    mov  x3, #0x18\n"              /* 放行 EL1 访问虚拟定时器/计数器 */
"    msr  cnthctl_el2, x3\n"
"    msr  cntvoff_el2, xzr\n"
"    adr  x3, 1f\n"
"    msr  elr_el2, x3\n"
"    mov  x3, #0x5\n"               /* EL1h：使用 SP_EL1 */
"    msr  spsr_el2, x3\n"
"    eret\n"
"1:\n"
"    mrs  x0, mpidr_el1\n"
"    and  x0, x0, #0xFF\n"          /* cpu = Aff0 */
"    lsl  x0, x0, #14\n"            /* cpu * 16KB */
"    adrp x1, smp_stacks\n"
"    add  x1, x1, :lo12:smp_stacks\n"
"    add  x1, x1, x0\n"
"    add  sp, x1, #0x4000\n"        /* 栈顶（EL1h 的 SP_EL1） */
"    mov  x0, x2\n"                 /* C 入口参数：cpu 号 */
"    b    smp_secondary_entry\n"
);
static volatile int online_count = 1;     /* 主核已在线 */

int this_cpu_id(void) {
    unsigned long m;
    __asm__ volatile("mrs %0, mpidr_el1" : "=r"(m));
    return (int)(m & 0xFF);               /* Aff0：单簇下的核号 */
}

int smp_cpu_count(void) { return online_count; }

unsigned long smp_stack_top(int cpu) {
    if (cpu < 0 || cpu >= NCPU) return 0;
    return (unsigned long)&smp_stacks[cpu][2048];
}

    /* PSCI 调用：x0=function_id, x1..x3=参数；HVC 到 QEMU 的 PSCI 实现 */
static long psci_call(long fn, long a1, long a2, long a3) {
    register long x0 asm("x0") = fn;
    register long x1 asm("x1") = a1;
    register long x2 asm("x2") = a2;
    register long x3 asm("x3") = a3;
    __asm__ volatile("hvc #0" : "+r"(x0) : "r"(x1), "r"(x2), "r"(x3) : "memory");
    return x0;
}

#define PSCI_CPU_ON 0xC4000003L

    /* 次核在 PSCI 入口时 MMU 关闭；设置与主核相同的 MAIR/TCR/TTBR，再开 MMU */
static void secondary_mmu_enable(void) {
    unsigned long mair = 0x00000000000004FFUL;
    __asm__ volatile("msr mair_el1, %0" :: "r"(mair));

    unsigned long tcr = (16UL << 0) | (16UL << 16)
                      | (0UL << 14) | (2UL << 30)
                      | (3UL << 12) | (3UL << 28)
                      | (1UL << 8)  | (1UL << 24)
                      | (1UL << 10) | (1UL << 26)
                      | (2UL << 32);
    __asm__ volatile("msr tcr_el1, %0" :: "r"(tcr));
    __asm__ volatile("msr ttbr0_el1, %0" :: "r"((unsigned long)pg_l0));
    __asm__ volatile("msr ttbr1_el1, %0" :: "r"((unsigned long)pg_l0));
    __asm__ volatile("tlbi vmalle1; dsb sy; isb");

    unsigned long sctlr;
    __asm__ volatile("mrs %0, sctlr_el1" : "=r"(sctlr));
    sctlr |= (1UL << 0) | (1UL << 2) | (1UL << 12);   /* M + C + I */
    __asm__ volatile("msr sctlr_el1, %0; isb" :: "r"(sctlr));

    __asm__ volatile("msr cpacr_el1, %0" :: "r"(3UL << 20));  /* 放行 EL0 FP */
}

void smp_secondary_entry(unsigned long cpu_ctx) {
    int cpu = this_cpu_id();
    unsigned long sp = smp_stack_top(cpu);
    __asm__ volatile("mov sp, %0" :: "r"(sp));
    __asm__ volatile("msr daifset, #2" ::: "memory");   /* 先屏蔽中断 */

    __asm__ volatile("msr vbar_el1, %0; isb" :: "r"((unsigned long)exception_vectors));
    secondary_mmu_enable();

    gic_init_cpu();                 /* 使能本核 GICC + PPI 定时器 */
    gic_enable_irq(27);
    gic_enable_irq(30);
    proc_cpu_online(this_cpu_id()); /* 设置本核 per-cpu current / rq */

    kprintf("[smp] secondary online (mpidr=0x%x)\n", (unsigned long)this_cpu_id());

    timer_init(100);               /* 本核虚拟定时器 */
    irq_enable();
    extern void schedule(void);
    schedule();                    /* 首轮直接抢一个任务（不等第一个 timer tick） */
    smp_idle_loop();
}

void smp_idle_loop(void) {
    for (;;) {
        __asm__ volatile("wfe");    /* 等 SGI/定时器唤醒；wake 后 IRQ 里会 schedule */
    }
}

void smp_boot_secondaries(void) {
    long ver = psci_call(0x84000000L, 0, 0, 0);
    kprintf("[smp] PSCI version -> 0x%x\n", (int)ver);
    for (int cpu = 1; cpu < NCPU; cpu++) {
        long r = psci_call(PSCI_CPU_ON, cpu /* target Aff0 */,
                           (long)(unsigned long)smp_secondary_entry_asm, cpu);
        if (r == 0) {
            online_count++;
        } else {
            /* -smp 1 时 cpu1 就返回错误；直接停止探测 */
            break;
        }
    }
    kprintf("[smp] online cpus: %d\n", online_count);
    /* 主动踢醒每个次核，让它立刻进入调度（不必等它的第一个定时器 tick） */
    for (int cpu = 1; cpu < online_count; cpu++) gic_send_sgi(cpu, 0);
}

void smp_kick_cpu(int cpu) {
    if (cpu < 0 || cpu >= NCPU) return;
    gic_send_sgi(cpu, 1);           /* IPI_WAKE：唤醒 wfe 中的核 */
}
