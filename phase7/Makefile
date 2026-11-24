CROSS  := aarch64-elf-
CC     := $(CROSS)gcc
AS     := $(CROSS)as
LD     := $(CROSS)gcc
OBJCOPY:= $(CROSS)objcopy
QEMU   := qemu-system-aarch64

    # 内核编译：保持 -mgeneral-regs-only（内核永不使用浮点/SIMD 寄存器，
    # 这样上下文切换只需保存用户任务自己的 FP 现场，见 sched.S）
CFLAGS  := -g -std=gnu99 -ffreestanding -O0 -Wall -Wextra -mgeneral-regs-only
ASFLAGS := -g
LDFLAGS := -g -T linker.ld -ffreestanding -nostdlib -lgcc

TARGET_ELF := kernel.elf
TARGET_BIN := kernel.bin
OBJS := boot.o vectors.o sched.o uart.o kprintf.o dtb.o mm.o heap.o gic.o timer.o irq.o proc.o syscall.o elf.o user_elf.o kernel.o

    # 用户态构建交给 user/Makefile：libmini.a + 五个演示程序 ELF
USER_PROGS := user/hello.elf user/args.elf user/malloc-test.elf user/crash.elf user/float.elf
USER_SRCS  := $(wildcard user/*.c user/*.S user/*.h) user/user.ld user/Makefile
USER_STAMP := user/.stamp

all: $(TARGET_BIN)

    # 用户源码任意变化 → 让 user/Makefile 重建库与全部 ELF，然后落一个 stamp。
    # 用 stamp 而不是让每个 .elf 各自触发 make，避免一次构建重复执行多次子 make。
$(USER_STAMP): $(USER_SRCS)
	$(MAKE) -C user
	touch $@

    # ELF 缺失（例如手工删过）时补跑子 make；正常情况下 stamp 已覆盖。
$(USER_PROGS): $(USER_STAMP)
	@test -f $@ || $(MAKE) -C user

    # 把演示 ELF 合并成 C 字节数组（user_elf.c/h），供内核按名字 exec。
    # 用 stamp 统一两个产物：user_elf.c 与 user_elf.h 必须同一次生成，避免只更新一个。
user_elf.stamp: $(USER_PROGS) tools/regen_user.py
	python3 tools/regen_user.py
	touch $@

user_elf.c user_elf.h: user_elf.stamp
	@test -f $@ || python3 tools/regen_user.py

    # 内核所有 .o 都要能看到 user_elf.h 的 prog_* 声明（proc.c/kernel.c 引用）
$(OBJS): user_elf.h

regen-user: $(USER_PROGS)
	python3 tools/regen_user.py
	touch user_elf.stamp

$(TARGET_ELF): $(OBJS) linker.ld
	$(LD) $(LDFLAGS) -o $@ $(OBJS)

$(TARGET_BIN): $(TARGET_ELF)
	$(OBJCOPY) -O binary $< $@

%.o: %.c
	$(CC) $(CFLAGS) -c $< -o $@

%.o: %.S
	$(CC) $(ASFLAGS) -c $< -o $@

qemu: $(TARGET_BIN)
	$(QEMU) -M virt -cpu cortex-a53 -nographic -kernel $(TARGET_BIN)

qemugdb: $(TARGET_BIN)
	$(QEMU) -M virt -cpu cortex-a53 -nographic -kernel $(TARGET_BIN) -S -s

clean:
	$(MAKE) -C user clean
	rm -f $(OBJS) $(TARGET_ELF) $(TARGET_BIN) user/.stamp user_elf.stamp

.PHONY: all qemu qemugdb clean regen-user
