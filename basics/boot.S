.section .text.boot
.global _start

_start:
    /* 读取当前 CPU 的 ID（存于 mpidr_el1 系统寄存器） */
    mrs     x1, mpidr_el1
    and     x1, x1, #3       /* 取核心编号（0/1/2/3） */
    cbz     x1, core_zero    /* 是 0 号核心则继续，否则休眠 */

hang:
    wfe                     /* 其他核心：低功耗等待 */
    b       hang

core_zero:
    /* 把栈指针设为 _start 的地址（linker.ld 链接基址 0x40080000） */
    ldr     x1, =_start
    mov     sp, x1

    bl      kernel_main      /* 跳入 C 主函数 */

    b       hang             /* 若返回则死循环 */
