CROSS  := aarch64-elf-
CC     := $(CROSS)gcc
AS     := $(CROSS)as
LD     := $(CROSS)gcc
OBJCOPY:= $(CROSS)objcopy
QEMU   := qemu-system-aarch64

    # 内核编译：保持 -mgeneral-regs-only（内核永不使用浮点/SIMD 寄存器）
CFLAGS  := -g -std=gnu99 -ffreestanding -O0 -Wall -Wextra -mgeneral-regs-only
ASFLAGS := -g
LDFLAGS := -g -T linker.ld -ffreestanding -nostdlib -lgcc

TARGET_ELF := kernel.elf
TARGET_BIN := kernel.bin
OBJS := boot.o vectors.o sched.o uart.o kprintf.o dtb.o mm.o heap.o gic.o timer.o irq.o proc.o syscall.o elf.o vfs.o initramfs.o initramfs_data.o signal.o spinlock.o smp.o user_elf.o kernel.o

    # 用户态构建交给 user/Makefile：libmini.a + 八个演示程序 ELF
USER_PROGS := user/hello.elf user/args.elf user/cat.elf user/ls.elf user/exec.elf \
              user/malloc-test.elf user/crash.elf user/float.elf \
              user/handler-sigsegv.elf user/kill-demo.elf user/mask-demo.elf user/cow-demo.elf
USER_SRCS  := $(wildcard user/*.c user/*.S user/*.h) user/user.ld user/Makefile
USER_STAMP := user/.stamp

    # initramfs 打包输入：程序 ELF + 数据文件 + 打包脚本
INITRAMFS_SRCS := user/motd.txt tools/mkinitramfs.py

all: $(TARGET_BIN)

    # 用户源码任意变化 → 子 make 重建库与全部 ELF，然后落 stamp
$(USER_STAMP): $(USER_SRCS)
	$(MAKE) -C user
	touch $@

    # ELF 缺失（例如手工删过）时补跑子 make
$(USER_PROGS): $(USER_STAMP)
	@test -f $@ || $(MAKE) -C user

    # 嵌入数组（P7 兜底）：user_elf.c/h 由脚本生成
user_elf.stamp: $(USER_PROGS) tools/regen_user.py
	python3 tools/regen_user.py
	touch $@

user_elf.c user_elf.h: user_elf.stamp
	@test -f $@ || python3 tools/regen_user.py

    # initramfs（P8 主路径）：真实 cpio newc 归档 → initramfs_data.c/h
initramfs_data.stamp: $(USER_PROGS) $(INITRAMFS_SRCS)
	python3 tools/mkinitramfs.py
	touch $@

initramfs_data.c initramfs_data.h: initramfs_data.stamp
	@test -f $@ || python3 tools/mkinitramfs.py

    # 内核所有 .o 都要能看到 prog_*（回退）与 initramfs_cpio 的声明
$(OBJS): user_elf.h initramfs_data.h

regen-user: $(USER_PROGS)
	python3 tools/regen_user.py
	touch user_elf.stamp

regen-initramfs: $(USER_PROGS)
	python3 tools/mkinitramfs.py
	touch initramfs_data.stamp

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
	rm -f $(OBJS) $(TARGET_ELF) $(TARGET_BIN) user/.stamp user_elf.stamp initramfs_data.stamp
	rm -rf .initramfs_root

.PHONY: all qemu qemugdb clean regen-user regen-initramfs
