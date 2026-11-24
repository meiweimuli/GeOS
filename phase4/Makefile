CROSS  := aarch64-elf-
CC     := $(CROSS)gcc
AS     := $(CROSS)as
LD     := $(CROSS)gcc
OBJCOPY:= $(CROSS)objcopy
QEMU   := qemu-system-aarch64

CFLAGS  := -g -std=gnu99 -ffreestanding -O0 -Wall -Wextra -mgeneral-regs-only
ASFLAGS := -g
LDFLAGS := -g -T linker.ld -ffreestanding -nostdlib -lgcc

TARGET_ELF := kernel.elf
TARGET_BIN := kernel.bin
OBJS := boot.o vectors.o sched.o uart.o kprintf.o dtb.o mm.o heap.o gic.o timer.o irq.o proc.o syscall.o kernel.o

all: $(TARGET_BIN)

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
	rm -f $(OBJS) $(TARGET_ELF) $(TARGET_BIN)

.PHONY: all qemu qemugdb clean
