#pragma once
    /* syscall.h — 系统调用号与分发 */

#define SYS_WRITE  64  /* write(fd, buf, len) */
#define SYS_GETPID 172  /* getpid() */
#define SYS_EXIT   93  /* exit(code) */

struct pt_regs;
void handle_syscall(struct pt_regs *regs);