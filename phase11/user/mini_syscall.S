    /* user/mini_syscall.S — 裸系统调用桩
      按 AAPCS64 把 C 参数搬到内核约定寄存器：
        C 调用形式：syscall(n, a0, a1, a2, a3)
        内核约定：x8 = 调用号，x0..x2 = 参数（P6 内核最多读 3 个），返回值在 x0。
      这一层不做 errno 处理——errno 契约在 mini_syscall.c 的 wrapper 里统一实现。 */
.section .text
.global syscall
.type syscall, %function
syscall:
    mov  x8, x0               /* x8 = n（第 1 个 C 参数 → 调用号寄存器） */
    mov  x0, x1               /* x0 = a0（第 2 个 C 参数 → 内核第 1 参数） */
    mov  x1, x2               /* x1 = a1 */
    mov  x2, x3               /* x2 = a2 */
    mov  x3, x4               /* x3 = a3（当前内核未用，先搬好，方便 P8 扩展） */
    svc  #0                   /* 陷入 EL1；异常返回后 x0 = 内核返回值（负值表示 -errno） */
    ret                       /* 返回 C 调用者；x0 即 syscall() 的返回值 */
.size syscall, . - syscall

    /* __sigreturn_trampoline — 用户态信号返回桩
       内核递达信号时把 handler 的 LR（x30）设为本符号地址：
       handler 执行 ret → 跳到这里 → 发 sigreturn → 内核从 sigframe 恢复现场。
       该桩由 libmini 编进每个用户程序，signal() 时把地址一并交给内核。 */
.global __sigreturn_trampoline
.type __sigreturn_trampoline, %function
__sigreturn_trampoline:
    mov  x8, #139             /* x8 = SYS_SIGRETURN（与内核 syscall.h 一致） */
    svc  #0                   /* 陷入内核；正常情况下 ERET 回被中断点，不返回 */
    b    .                    /* 防御：sigreturn 失败时死循环，避免跑飞 */
.size __sigreturn_trampoline, . - __sigreturn_trampoline
