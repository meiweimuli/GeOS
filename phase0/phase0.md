# GeOS Phase 0 详解：地基（栈 / 异常向量 / 串口 / kprintf）

> 目标读者：正在学习操作系统、想把"Linux 内核理论"翻译成"亲手写的 ARM64 内核"的人。
> 本阶段让 GeOS 从一个"只会打印字符串"的 stub，变成一个"会说话、不会自杀"的内核。

---

## 0. 与 basics 的差异

| 维度 | basics | phase0（本阶段） | 原因 |
|------|--------|-------------------|------|
| 栈 | 无预留，`mov sp,_start` 指向 `0x40080000`，向下踩低地址 | `.bss` 末尾预留 64KB，`sp=stack_top`，变量在前栈在后，溢出撞变量区可观察 | 安全、可调试 |
| BSS 清零 | 无，依赖 QEMU 上电清零 | `boot.S` 显式 `__bss_start→__bss_end` 逐 8 字节清零 | 不靠运气，符合 C 规范 |
| EL 降权 | 无 | `boot.S` `CurrentEL`→`HCR_EL2.RW=1`→`ELR/SPSR`→`eret` 降至 EL1 | 适配 QEMU EL2/EL1 启动 |
| 异常向量 | 无 | 16 入口 2KB 对齐，`VBAR_EL1` 安装，`type` 每入口 `mov x1,#n` | 崩溃可诊断 |
| 异常处理 | 无 | `decode_ec`（AArch64 正确值）+ `ESR/FAR` + 全寄存器 + `System halted` 死循环 | 现场完整 |
| 串口 | 直接写 `DR` | 轮询 `FR.TXFF(bit5)` 再写 `DR` | MMIO 正确范式 |
| 格式化输出 | 无 | `kprintf %d/%u/%x/%p/%s/%c` | 调试眼睛 |

---

## 1. `linker.ld` — 变量在前、栈在后

```ld
.bss : {
    . = ALIGN(16);
    __bss_start = .;        /* BSS 起点：供 boot.S 清零 */
    *(COMMON)               /* 未初始化全局变量 */
    *(.bss)                 /* 未初始化静态变量 */
    stack_bottom = .;       /* 栈底（低地址） */
    . = . + 0x10000;       /* 预留 64KB 栈空间 */
    stack_top = .;         /* 栈顶（高地址） */
    __bss_end = .;          /* 内核映像结束 */
}
```

* ARM64 栈**向下生长**，`sp` 指向高地址 `stack_top`。
* 变量在前、栈在后：若栈溢出，会向下**先破坏变量区**（可被哨兵观察），而非静默覆盖代码段；且 `__bss_end` 恰好是栈顶，`mm_init` 的空闲起点自然跳过栈。
* `__bss_start/__bss_end` 供 `boot.S` 清零，避免 QEMU 冷启动"恰好为 0"的侥幸。

---

## 2. `boot.S`

### 2.1 多核 parking
```asm
mrs  x0, mpidr_el1
and  x0, x0, #3
cbz  x0, core_zero
1:  wfe
    b   1b
```
只让 0 号核心继续，其余 `wfe` 休眠。

### 2.2 EL2→EL1 降权
```asm
mrs  x0, CurrentEL
cmp  x0, #0x8
b.eq drop_to_el1
```
`CurrentEL[3:2]=0x4(EL1)/0x8(EL2)`，QEMU 两种启动级别都要处理；`HCR_EL2.RW=1, ELR_EL2=el1_setup, SPSR_EL2=0x5(EL1h), eret`。

### 2.3 BSS 清零（本阶段新增）
```asm
ldr  x0, =__bss_start
ldr  x1, =__bss_end
mov  x2, #0
1:  cmp  x0, x1
    b.hs 2f
    str  x2, [x0], #8
    b    1b
2:
```
显式置零，不依赖 QEMU 上电 RAM 状态，满足 C 对 `.bss` 的要求。

### 2.4 设栈 + 装向量表
```asm
ldr  x1, =stack_top
mov  sp, x1
ldr  x0, =exception_vectors
msr  VBAR_EL1, x0
isb
bl   kernel_main
```

---

## 3. `vectors.S`

* 2KB 对齐（`VBAR` 要求 `bits[10:0]=0`），16 入口各 `0x80` 字节，四组 `EL1t/EL1h/EL0-64/EL0-32 × sync/IRQ/FIQ/SError`。
* 每入口通过宏 `EXCEPTION_ENTRY type` 展开为 `mov x1,#type; bl handle_exception`，`type 0..15` 保留槽位编号（非硬编码 `0`），`handle_exception` 可据此区分来源。

---

## 4. `kernel.c`

### 4.1 串口与 kprintf

**串口**：`UART0_DR`(偏移 0) 写字符、`UART0_FR`(偏移 0x18) 读状态。发送前必须等 `FR` 的 `bit5=TXFF`（发送 FIFO 满）为 0：

```c
while (UART0_FR & (1u << 5)) { }   /* 忙等：FIFO 满则空转 */
UART0_DR = (unsigned int)c;        /* FIFO 有空位才写 */
```
这是 MMIO 的"读状态 → 等条件 → 写数据"范式。

**kprintf（可变参数）**：用 `<stdarg.h>` 的 `va_list` 遍历不定长参数。AArch64 下前 8 个参数通过 x0-x7 寄存器传入（AAPCS64），`va_arg` 逐个取出：

```c
void kprintf(const char *fmt, ...) {
    va_list ap;  va_start(ap, fmt);      /* ap 指向第一个可变参数 */
    for (; *fmt; fmt++) {
        if (*fmt != '%') { uart_putchar(*fmt); continue; }  /* 普通字符直发 */
        fmt++;                            /* 跳过 '%' */
        switch (*fmt) {
            case 'd': {                   /* 有符号十进制 */
                long v = (long)va_arg(ap, int);   /* 按 int 取，转 long 处理负号 */
                if (v < 0) { uart_putchar('-'); v = -v; }
                print_dec((unsigned long)v);
                break;
            }
            case 'u':                     /* 无符号十进制 */
                print_dec((unsigned long)va_arg(ap, unsigned int));
                break;
            case 'x': case 'p':           /* 十六进制 / 指针 */
                print_hex((unsigned long)va_arg(ap, unsigned long));
                break;
            case 's': {                   /* 字符串 */
                const char *s = va_arg(ap, const char *);
                while (*s) uart_putchar(*s++);
                break;
            }
            case 'c': uart_putchar((char)va_arg(ap, int)); break;  /* 字符 */
            case '%': uart_putchar('%'); break;                     /* 转义 */
        }
    }
    va_end(ap);
}
```

- `print_dec` 递归打印十进制（`n>=10` 先打高位）；`print_hex` 把 `n` 从低位写进 `buf`，再倒序打出。
- `%d/%u` 取 `int`、`%x/%p` 取 `unsigned long`、`%s/%c` 取指针/整数——`va_arg` 的类型必须与实际传参一致，否则取值错位（AArch64 寄存器传参高 32 位未定义）。

### 4.2 `decode_ec`（本阶段勘误）
之前误用 AArch32 的 EC（例如把 `SVC` 写成 `0x11`），现已按 ARM DDI 0487 更正为 AArch64：
`0x00 Unknown / 0x15 SVC(AArch64) / 0x24 Data Abort(lower) / 0x25 Data Abort(same) / 0x20/0x21 IAbort / 0x30-0x35 Breakpoint/Step/Watchpoint / 0x3C BRK` 等。

### 4.3 完整 `handle_exception`
```c
void handle_exception(struct pt_regs *regs, int type) {
    unsigned long esr, far;
    mrs esr_el1;               /* 读异常状态寄存器 */
    mrs far_el1;               /* 读故障地址寄存器 */
    ec = (esr >> 26) & 0x3F;
    kprintf("type=%d ESR=0x%x EC=0x%x(%s) FAR=0x%x PC=0x%x SP=0x%x PSTATE=0x%x\n", ...);
    for (i 0..30) kprintf("x%d=0x%x ");
    kprintf("System halted.\n"); while(1){}
}
```
打印向量槽位、`ESR/EC/ISS` 解码、`FAR`、全部 31 个通用寄存器、`SP/PC/PSTATE`，最后 `System halted` 死循环——崩溃"死得明白"。

---

## 5. 编译与运行

### Windows (PowerShell / CMD)
```powershell
aarch64-elf-as boot.S -o boot.o
aarch64-elf-as vectors.S -o vectors.o
aarch64-elf-gcc -c kernel.c -o kernel.o -std=gnu99 -ffreestanding -O2 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -T linker.ld -o kernel.elf -ffreestanding -nostdlib boot.o vectors.o kernel.o -lgcc
aarch64-elf-objcopy -O binary kernel.elf kernel.bin
qemu-system-aarch64 -M virt -cpu cortex-a53 -nographic -kernel kernel.bin
```

### macOS / Linux
```bash
aarch64-elf-as boot.S -o boot.o
aarch64-elf-as vectors.S -o vectors.o
aarch64-elf-gcc -c kernel.c -o kernel.o -std=gnu99 -ffreestanding -O2 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -T linker.ld -o kernel.elf -ffreestanding -nostdlib boot.o vectors.o kernel.o -lgcc
aarch64-elf-objcopy -O binary kernel.elf kernel.bin
qemu-system-aarch64 -M virt -cpu cortex-a53 -nographic -kernel kernel.bin
# 后台定时结束（macOS 无 timeout）
qemu-system-aarch64 -M virt -cpu cortex-a53 -nographic -kernel kernel.bin &
QPID=$!; sleep 3; kill $QPID
```

* `LOAD segment with RWX` 警告可忽略（未开 MMU）。
* 实际 QEMU 输出（非虚构，`kernel.bin` @ `0x40080000`）：
```
Hello ARM64 Bare-Metal!
GeOS Phase 0: exception vectors + kprintf ready.
About to trigger an undefined instruction...

!!! Kernel Exception !!!
type = 4 (vector slot)
ESR  = 0x2000000  EC=0x0 (Unknown) ISS=0x0
FAR  = 0x0
PC   = 0x40081754
SP   = 0x40091c70
PSTATE = 0x800003c5
x0=0x40081add x1=0x90 x2=0x0 x3=0x0
...
System halted.
```
`type=4` 即 `0x200` 的 `EL1/SP_EL1 同步异常`，`EC=0x0 Unknown` 对应 `udf #0`，`PC` 指向该指令地址（`0x40080000` 基址 + 偏移），`SP` 落在 `stack_top` 附近，验证栈与向量表均正确。

---

## 6. 小结

本阶段补齐安全栈、BSS 清零、向量表与完整异常诊断，为后续 `MMU/中断/调度` 提供可信的脚手架。
