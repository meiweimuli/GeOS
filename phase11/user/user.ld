    /* user/user.ld — 用户程序链接脚本
      与内核约定：用户代码基址 0x400000（内核 elf_load 按 PT_LOAD 映射）。
      各节紧凑排布，配合 -z max-page-size=4096 避免 64KB 页对齐空洞。
      暴露 __bss_start/__bss_end 供 crt0 清零用户 BSS。
      用户栈由内核单独映射在 0x410000；堆由 brk 从 0x420000 起动态增长。 */
ENTRY(_start)

SECTIONS {
    . = 0x400000;                 /* 用户虚拟地址起点：必须与内核 USER 约定一致 */
    .text   : { *(.text*) }       /* 代码 */
    .rodata : { *(.rodata*) }     /* 只读数据（printf 的格式串/数字表在这里） */
    .data   : { *(.data*) }       /* 已初始化可写数据 */
    . = ALIGN(16);                /* BSS 起点 16 字节对齐，crt0 按字节清零也快 */
    __bss_start = .;              /* crt0 清零区间的起点符号 */
    .bss    : { *(.bss*) *(COMMON) }  /* 未初始化全局/静态变量（含 errno） */
    . = ALIGN(16);
    __bss_end = .;                /* 清零区间的终点符号（不含） */
}
