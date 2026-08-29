#pragma once
    /* user_elf.h — 三个演示程序的 ELF 镜像声明，由 tools/regen_user.py 生成 */
    /* 每次修改 user 目录下的 .c 文件后执行 `make regen-user` 重新生成 */
extern unsigned char prog_hello[];
extern unsigned int prog_hello_len;
extern unsigned char prog_crash[];
extern unsigned int prog_crash_len;
extern unsigned char prog_float[];
extern unsigned int prog_float_len;
