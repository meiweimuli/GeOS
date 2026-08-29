/* boot.S — 内核最早执行的汇编入口（运行在 EL2 或 EL1）
   职责：多核 parking、必要时从 EL2 降到 EL1、清 BSS、设置内核栈、
         安装异常向量表（VBAR_EL1）、跳入 C 主函数。 */

.section .text.boot
.global _start

_start:
    /* === 多核处理：只让 0 号核心启动，其余休眠 === */
    /* mpidr_el1 的 [1:0] 是当前 CPU 核心编号（QEMU virt 为单簇） */
    mrs  x0, mpidr_el1
    and  x0, x0, #3
    cbz  x0, core_zero     /* 是 0 号核心 → 继续启动 */
    /* 其它核心：进入低功耗等待，避免抢跑 */
1:  wfe
    b   1b

core_zero:
    /* === 判断当前异常级别（Exception Level, EL） === */
    /* CurrentEL 的 [3:2] 位表示当前 EL：EL1=0b01(0x4)，EL2=0b10(0x8)
       QEMU -kernel 可能直接以 EL1 启动，也可能以 EL2 启动，两种都要处理。 */
    mrs  x0, CurrentEL
    cmp  x0, #0x8
    b.eq drop_to_el1       /* 若处于 EL2，先降权到 EL1 */
    b    el1_setup

drop_to_el1:
    /* 从 EL2 通过 eret 切回 EL1：
       1) 设置 HCR_EL2.RW=1（EL1 为 AArch64）并关闭虚拟化陷阱 */
    mov  x1, #(1 << 31)       /* bit31 RW=1: EL1 AArch64 */
    msr  HCR_EL2, x1
    /* 2) ELR_EL2 = 降权后要继续执行的地址（el1_setup） */
    adr  x1, el1_setup
    msr  ELR_EL2, x1
    /* 3) SPSR_EL2：设置返回状态为 EL1h（M=0b0101，使用 SP_EL1，开中断） */
    mov  x1, #0x5
    msr  SPSR_EL2, x1
    /* 4) eret：真正从 EL2 跳回 EL1 的 el1_setup 继续执行 */
    eret

el1_setup:
    /* === BSS 清零：显式置零，不依赖 QEMU 冷启动运气 === */
    /* C 语言要求未初始化全局/静态变量为 0，必须在进入 C 之前清零 */
    ldr  x0, =__bss_start
    ldr  x1, =__bss_end
    mov  x2, #0
1:  cmp  x0, x1
    b.hs 2f
    str  x2, [x0], #8
    b    1b
2:

    /* === 设置内核栈 === */
    /* 把栈指针指向 linker 预留的栈顶（高地址），栈向低地址生长。 */
    ldr  x1, =stack_top
    mov  sp, x1

    /* === 安装异常向量表 === */
    /* VBAR_EL1 保存向量表基址，对应 x86 的 MSR_LSTAR。
       发生任何异常/中断时，CPU 据此跳转到对应处理入口。 */
    ldr  x0, =exception_vectors
    msr  VBAR_EL1, x0
    isb                      /* 指令同步屏障：确保 VBAR 写入立即生效 */

    /* === 跳入 C 语言主函数 === */
    bl   kernel_main

    /* 若 C 函数返回，进入死循环休眠（不应发生） */
hang:
    b    hang
