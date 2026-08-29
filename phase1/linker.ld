ENTRY(_start)

SECTIONS
{
    /* 内核以裸二进制（.bin）形式被 QEMU -kernel 加载；
       QEMU virt 会把裸二进制放到 0x40080000（RAM 基址 + 512KB 偏移），
       因此链接基址必须与之对应，否则绝对地址会错乱 */
    . = 0x40080000;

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
        __bss_end = .;          /* 内核映像结束，空闲内存从此开始 */
    }
}
