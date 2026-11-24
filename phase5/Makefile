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
OBJS := boot.o vectors.o sched.o uart.o kprintf.o dtb.o mm.o heap.o gic.o timer.o irq.o proc.o syscall.o elf.o user_elf.o kernel.o

# user program (optional regeneration, already committed)
USER_ELF   := user_exec.elf
USER_BIN   := user_exec.bin

all: $(TARGET_BIN)

$(USER_ELF): user_exec.S
	$(CC) $(ASFLAGS) -c $< -o user_exec.o
	$(LD) -Ttext 0x400000 -ffreestanding -nostdlib user_exec.o -o $@ -lgcc

$(USER_BIN): $(USER_ELF)
	$(OBJCOPY) -O binary $< $@

regen-user:
	python3 -c "import pathlib; d=pathlib.Path('$(USER_BIN)').read_bytes(); open('user_elf.h','w').write('extern unsigned char user2_elf[];\nextern unsigned int user2_elf_len;\n'); open('user_elf.c','w').write('unsigned char user2_elf[] = {'+','.join(hex(b) for b in d)+'};\nunsigned int user2_elf_len = '+str(len(d))+';\n')"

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
	rm -f $(OBJS) $(TARGET_ELF) $(TARGET_BIN) user_exec.o $(USER_ELF) $(USER_BIN)

.PHONY: all qemu qemugdb clean
