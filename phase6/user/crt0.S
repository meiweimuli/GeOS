    /* user/crt0.S — 用户程序入口（AArch64 ELF ABI 约定）
      内核构造的初始栈按 AAPCS64 布局：sp 指向 argc，argv = sp+8。
      _start 读出 argc/argv 后调用 C 的 main(argc, argv)，main 返回则 exit(0)。 */
.section .text
.global _start
_start:
    mov  x0, sp          /* x0 = 初始 sp（指向 argc） */
    add  x1, x0, #8      /* x1 = argv = sp + 8（跳过 argc 一词） */
    ldr  x0, [x0]        /* x0 = argc = *(unsigned long*)sp */
    bl   main            /* main(argc, argv) */
    mov  x8, #93         /* 系统调用 93 = exit */
    mov  x0, #0          /* 退出码 0 */
    svc  #0              /* 陷入内核退出 */
1:  b    1b              /* 不应到达，保险死循环 */
