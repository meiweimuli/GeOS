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

    # 用户程序编译：放开浮点（Phase 6 要求 EL0 能真正算浮点）
UCFLAGS := -g -std=gnu99 -ffreestanding -O0 -Wall -Wextra

TARGET_ELF := kernel.elf
TARGET_BIN := kernel.bin
OBJS := boot.o vectors.o sched.o uart.o kprintf.o dtb.o mm.o heap.o gic.o timer.o irq.o proc.o syscall.o elf.o user_elf.o kernel.o

    # 用户程序（编译为 ELF 后嵌入内核）
USER_PROGS := user/hello-args.elf user/crash.elf user/float.elf

all: $(TARGET_BIN)

    # 用户程序编译规则：crt0（_start）+ 各自的 C 源，链接到 0x400000。
    # -z max-page-size=4096：防止默认 64KB 页对齐在 ELF 里留大空洞（镜像嵌进内核会白白占空间）
user/%.elf: user/%.c user/crt0.S user/geos.h user/user.ld
	$(CC) $(ASFLAGS) -c user/crt0.S -o user/crt0.o
	$(CC) $(UCFLAGS) -c $< -o user/$*.o
	$(LD) -T user/user.ld -z max-page-size=4096 -ffreestanding -nostdlib user/crt0.o user/$*.o -o $@ -lgcc

    # 嵌入数组：user_elf.c/h 由脚本生成（已提交，程序更新后自动再生成）
user_elf.c: $(USER_PROGS) tools/regen_user.py
	python3 tools/regen_user.py

regen-user: $(USER_PROGS)
	python3 tools/regen_user.py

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
	rm -f $(OBJS) $(TARGET_ELF) $(TARGET_BIN) user/crt0.o user/hello-args.o user/crash.o user/float.o $(USER_PROGS)

.PHONY: all qemu qemugdb clean regen-user
