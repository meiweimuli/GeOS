ENTRY(_start)

SECTIONS
{
    /* QEMU virt 的 RAM 从物理地址 0x40000000 开始，内核加载到这里 */
    . = 0x40000000;

    /* 代码段：必须保证 .text.boot 排在最前面，
       因为 QEMU 启动后会直接跳到镜像首字节（即 _start）执行 */
    .text : {
        *(.text.boot)
        *(.text)
    }

    .rodata : { *(.rodata) }
    .data   : { *(.data) }

    /* 未初始化数据段 + 内核栈：变量在前、栈在后
       栈溢出会向下撞到可观察的变量区，而非静默破坏代码段 */
    .bss : {
        . = ALIGN(16);          /* 栈按 16 字节对齐，符合 ARM64 调用规范 */
        __bss_start = .;        /* BSS 起点：用于 boot.S 清零 */
        *(COMMON)               /* 未初始化全局变量 */
        *(.bss)                 /* 未初始化静态变量 */
        stack_bottom = .;       /* 栈底（低地址） */
        . = . + 0x10000;        /* 预留 64KB 作为内核栈空间 */
        stack_top = .;          /* 栈顶（高地址）；sp 指向这里，向下生长 */
        __bss_end = .;          /* 内核映像结束 */
    }
}
