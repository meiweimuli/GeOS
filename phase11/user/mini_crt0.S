    /* user/mini_crt0.S — libmini 的程序入口（AArch64 ELF ABI）
      职责（D2 决策）：
        ① 从内核构造的初始栈读 argc/argv（sp → argc，sp+8 → argv[]）
        ② 清零 .bss（用户程序自己的全局/静态变量区，内核不替我们清）
        ③ 调 main(argc, argv)
        ④ main 返回后调 exit(返回值)——由 libc 包装成 SYS_EXIT
      注意：本文件与 libmini 一起链接，_start 是 user.ld 的 ENTRY。 */
.section .text
.global _start
.type _start, %function
_start:
    mov  x19, sp              /* x19（callee-saved）= 初始栈指针；跨 bl main 不会丢 */
    adrp x0, __bss_start      /* x0 = .bss 起始页基址（页对齐的 PC 相对寻址） */
    add  x0, x0, :lo12:__bss_start  /* 补上页内偏移，得到精确地址 */
    adrp x1, __bss_end        /* x1 = .bss 结束页基址 */
    add  x1, x1, :lo12:__bss_end    /* 补页内偏移 */
1:  cmp  x0, x1              /* 还没清到结尾？ */
    b.hs 2f                   /* x0 >= x1 → 清完了，跳到 2 */
    strb wzr, [x0], #1        /* *x0 = 0（wzr 恒零），然后 x0++ */
    b    1b                   /* 继续下一个字节 */
2:  ldr  w0, [x19]           /* x0 = argc = *(int*)初始 sp（w0 写零扩展进 x0） */
    add  x1, x19, #8          /* x1 = argv 数组首地址 = sp + 8（跳过 argc 那个 8 字节槽） */
    bl   main                 /* main(argc, argv)，返回值在 w0/x0 */
    bl   exit                 /* exit(main(...))：正常返回路径统一走 exit */
3:  b    3b                   /* exit 不会返回；保险死循环（防止跑飞） */
.size _start, . - _start
