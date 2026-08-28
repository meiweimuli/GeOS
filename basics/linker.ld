ENTRY(_start)

SECTIONS
{
    /* QEMU virt 的 RAM 从物理地址 0x40000000 开始，内核就加载到这里 */
    . = 0x40000000;

    /* 代码段：必须保证 .text.boot 排在最前面，
       因为 QEMU 启动后会直接跳到镜像首字节（即 _start）执行 */
    .text : {
        *(.text.boot)
        *(.text)
    }

    .rodata : { *(.rodata) }
    .data   : { *(.data) }

    .bss : {
        . = ALIGN(8);
        __bss_start = .;
        *(.bss COMMON)
        __bss_end = .;
    }
}
