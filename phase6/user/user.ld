    /* user/user.ld — 用户程序链接脚本
      用户程序从 0x400000 起（与内核约定的用户代码基址一致），
      各节连续紧凑布局（配合 -z max-page-size=4096，避免默认 64KB 页对齐产生的空洞），
      入口 _start。 */
ENTRY(_start)

SECTIONS {
    . = 0x400000;
    .text : { *(.text*) }
    .rodata : { *(.rodata*) }
    .data : { *(.data*) }
    .bss : { *(.bss*) }
}
