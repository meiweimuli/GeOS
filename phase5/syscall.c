    /* syscall.c — 系统调用分发（svc #0 → ESR.EC=0x15 → x8 为调用号） */
#include "syscall.h"
#include "pt_regs.h"
#include "proc.h"
#include "uart.h"
#include "kprintf.h"

    /* x0-x7 传参，x8 为调用号，返回值放 x0（通过 regs->x[0] 返回 EL0） */
void handle_syscall(struct pt_regs *regs) {
    unsigned long esr;
    __asm__ volatile("mrs %0, esr_el1" : "=r"(esr));
    unsigned long ec = (esr >> 26) & 0x3F;
    if (ec != 0x15) {
        unsigned long far; __asm__ volatile("mrs %0, far_el1" : "=r"(far));
        kprintf("unknown sync EC=0x%x PC=0x%x FAR=0x%x\n", (int)ec, regs->pc, far);
        return;
    }
    long num = regs->x[8];
    long ret = -1;
    switch (num) {
        case SYS_WRITE: {
            int fd = (int)regs->x[0];
            const char *buf = (const char *)regs->x[1];
            unsigned long len = regs->x[2];
            if (fd == 1 || fd == 2) {
                for (unsigned long i = 0; i < len; i++) uart_putchar(buf[i]);
                ret = len;
            } else ret = -1;
            break;
        }
        case SYS_GETPID:
            ret = current ? current->tid : -1;
            break;
        case SYS_FORK:
            ret = sys_fork(regs);
            break;
        case SYS_EXEC:
            ret = sys_exec((const char *)regs->x[0]);
            break;
        case SYS_WAIT:
            ret = sys_wait((int *)regs->x[0]);
            break;
        case SYS_EXIT:
            ret = sys_exit((int)regs->x[0]);
            break;
        default:
            kprintf("unknown syscall %d\n", (int)num);
            ret = -1;
            break;
    }
    regs->x[0] = ret;  /* 返回值 */
}