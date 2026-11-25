    # user/Makefile — 用户态构建体系（Phase 7）
    # 流程：crt0 + libc 源码 → libmini.a；每个演示程序（crt0 来自归档 + main）→ ELF。
    # 顶层 Makefile 只负责在 ELF 更新后重新生成 user_elf.c 并链接内核。
CROSS  := aarch64-elf-
CC     := $(CROSS)gcc
AR     := $(CROSS)ar
LD     := $(CROSS)gcc

    # 用户态编译：允许浮点（与内核的 -mgeneral-regs-only 相反）。
    # -fno-builtin：禁止编译器把 strlen/memcpy 等换成内建调用，确保链接到我们自己的实现。
UCFLAGS  := -g -std=gnu99 -ffreestanding -O0 -Wall -Wextra -fno-builtin
UASFLAGS := -g
ULDFLAGS := -T user.ld -z max-page-size=4096 -ffreestanding -nostdlib

    # 库目标：crt0 也进归档；链接时 user.ld 的 ENTRY(_start) 会把 mini_crt0.o 拉进来。
    # 注意 mini_syscall.S 与 mini_syscall.c 不能都叫 mini_syscall.o，故显式改名。
LIB_OBJS := mini_crt0.o mini_syscall_asm.o mini_syscall_c.o mini_string.o mini_stdio.o mini_stdlib.o

    # 演示程序（全部只用 mini.h 的 libc 接口）
PROGS := hello.elf args.elf cat.elf ls.elf exec.elf malloc-test.elf crash.elf float.elf \
         handler-sigsegv.elf kill-demo.elf mask-demo.elf cow-demo.elf

all: $(PROGS)

    # 汇编源单独规则（带 ASFLAGS；统一走 gcc 以支持调试信息）
mini_crt0.o: mini_crt0.S
	$(CC) $(UASFLAGS) -c $< -o $@

mini_syscall_asm.o: mini_syscall.S
	$(CC) $(UASFLAGS) -c $< -o $@

    # 与 mini_syscall.S 同名的 C 文件：产物改名 mini_syscall_c.o，避免目标冲突
mini_syscall_c.o: mini_syscall.c mini.h
	$(CC) $(UCFLAGS) -c $< -o $@

    # 所有 C 源（库与演示程序）共享同一组 freestanding 编译参数
%.o: %.c mini.h
	$(CC) $(UCFLAGS) -c $< -o $@

    # 最小 C 库静态归档
libmini.a: $(LIB_OBJS)
	$(AR) rcs $@ $^

    # 每个演示程序：main 目标文件 + crt0/libmini（静态链接），链接脚本固定 0x400000
%.elf: %.c libmini.a user.ld mini.h
	$(CC) $(UCFLAGS) -c $< -o $*.o
	$(LD) $(ULDFLAGS) $*.o -L. -lmini -lgcc -o $@

clean:
	rm -f *.o *.elf libmini.a

.PHONY: all clean
