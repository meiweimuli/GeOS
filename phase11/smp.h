    /* smp.h — 多核启动与核间通信（Phase 11）
      QEMU virt 的 DTB 用 PSCI（enable-method="psci", method="hvc"）而不是
      spin-table：本内核通过 HVC 调 PSCI CPU_ON 唤醒次核。
      次核入口设置自己的栈/向量表/MMU/GIC/定时器后进入调度循环。 */
#pragma once

#define NCPU 4   /* 最多支持 4 核（QEMU -smp 默认 1，演示用 -smp 2） */

    /* 本核编号（mpidr_el1.Aff0） */
int this_cpu_id(void);

    /* 已上线核数（启动完成后用于日志/演示） */
int smp_cpu_count(void);

    /* 启动次要核（PSCI CPU_ON）；在 proc_init 之后调用 */
void smp_boot_secondaries(void);

    /* 次核 C 入口（PSCI 跳到物理地址；此时 MMU 关闭） */
void smp_secondary_entry(unsigned long cpu_ctx) __attribute__((noreturn));

    /* 次核空闲循环（wfe 等中断） */
void smp_idle_loop(void) __attribute__((noreturn));

    /* 给目标核发 SGI 0（重调度）/ SGI 1（唤醒 wfe） */
void smp_kick_cpu(int cpu);

    /* 次核内核栈（在 smp.c 的 .bss） */
unsigned long smp_stack_top(int cpu);
