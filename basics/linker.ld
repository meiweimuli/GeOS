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

    .bss : {
        . = ALIGN(16);          /* ARM64 SP 需 16 字节对齐 */
        __bss_start = .;
        *(COMMON)
        *(.bss)
        *(.bss.*)
        __bss_end = .;
    }
}
