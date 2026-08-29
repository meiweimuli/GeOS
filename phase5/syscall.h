#pragma once
    /* syscall.h — 系统调用号与分发 */

#define SYS_WRITE  64
#define SYS_GETPID 172
#define SYS_EXIT   93
#define SYS_FORK   220
#define SYS_EXEC   221
#define SYS_WAIT   260

struct pt_regs;
void handle_syscall(struct pt_regs *regs);