#pragma once
    /* user_elf.h — 五个演示程序的 ELF 镜像声明，由 tools/regen_user.py 生成 */
    /* 每次修改 user 目录下的源码后执行 `make regen-user` 重新生成 */
extern unsigned char prog_hello[];
extern unsigned int prog_hello_len;
extern unsigned char prog_args[];
extern unsigned int prog_args_len;
extern unsigned char prog_cat[];
extern unsigned int prog_cat_len;
extern unsigned char prog_ls[];
extern unsigned int prog_ls_len;
extern unsigned char prog_exec[];
extern unsigned int prog_exec_len;
extern unsigned char prog_malloc_test[];
extern unsigned int prog_malloc_test_len;
extern unsigned char prog_crash[];
extern unsigned int prog_crash_len;
extern unsigned char prog_float[];
extern unsigned int prog_float_len;
extern unsigned char prog_handler_segv[];
extern unsigned int prog_handler_segv_len;
extern unsigned char prog_kill_demo[];
extern unsigned int prog_kill_demo_len;
extern unsigned char prog_mask_demo[];
extern unsigned int prog_mask_demo_len;
extern unsigned char prog_cow_demo[];
extern unsigned int prog_cow_demo_len;
