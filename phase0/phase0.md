# GeOS Phase 0 详解：地基（栈 / 异常向量 / 串口 / kprintf）

> 目标读者：正在学习操作系统、想把"Linux 内核理论"翻译成"亲手写的 ARM64 内核"的人。
> 本阶段让 GeOS 从一个"只会打印字符串"的 stub，变成一个"会说话、不会自杀"的内核。

---

## 0. 背景：为什么需要 Phase 0

上一阶段（chat 里最后的代码）的 GeOS 能打印，但有三个隐患：

1. **栈危险**：`mov sp, x1` 把栈指针设到 `0x40000000`（RAM 起点），栈向低地址生长会进入设备 MMIO 区，随时 fault。
2. **无异常向量表**：任何除零、野指针、未来的中断都会让 CPU 跑飞，QEMU 静默卡死，毫无线索。
3. **无格式化输出**：只有 `uart_print`，调试内存管理器时无法打印地址/数字。

Phase 0 把这三件事都补齐，并验证"内核崩溃能打印现场"。

---

## 1. `linker.ld` — 在 RAM 里给内核留一块栈

```ld
.bss : {
    . = ALIGN(16);
    stack_bottom = .;       /* 栈底（低地址） */
    . = . + 0x10000;       /* 预留 64KB 栈空间 */
    stack_top = .;         /* 栈顶（高地址） */
    *(COMMON)
    *(.bss)
}
```

- ARM64 栈**向下生长**（高地址 → 低地址），所以 `sp` 必须指向*高*地址 `stack_top`，内存用多少向 `stack_bottom` 方向扣减。
- `0x40000000` 是 QEMU `virt` 的 RAM 起点。`stack_top = 0x40000000 + ...`，整段都在 RAM 内，安全。
- 这对应 chat 里 x86 版本那个 16KB 的 `.bss` 栈——思路完全一致，只是 ARM64 上我们留了 64KB。

---

## 2. `boot.S` — 最早执行的汇编

### 2.1 多核 parking

```asm
mrs  x0, mpidr_el1
and  x0, x0, #3
cbz  x0, core_zero
1:  wfe
    b   1b
```

QEMU `virt` 是**多核**的，上电时所有核心同时开始执行 `_start`。若都跑，会抢着打印、抢着初始化，乱套。所以只让 **0 号核心**（`mpidr_el1` 的 `[1:0]` 为核心编号）继续，其余核心执行 `wfe`（低功耗休眠）后死循环。

> 呼应 chat：你已经在 `boot.S` 里埋下了 SMP 的种子——Phase 7 会让这些休眠核心醒来跑调度器。

### 2.2 从 EL2 降到 EL1（适配 QEMU 启动级别）

```asm
mrs  x0, CurrentEL
cmp  x0, #0x8
b.eq drop_to_el1
```

`CurrentEL` 的 `[3:2]` 位表示当前**异常级别（EL）**：EL1=0x4，EL2=0x8。QEMU `-kernel` 可能以 EL2 或 EL1 启动，两种都要处理。若在 EL2，用 `eret` 切回 EL1：

```asm
drop_to_el1:
    mov  x1, #0
    msr  HCR_EL2, x1      /* 关闭虚拟化陷阱，让 EL1 直接管异常 */
    adr  x1, el1_setup
    msr  ELR_EL2, x1      /* eret 后从这里继续 */
    mov  x1, #0x5
    msr  SPSR_EL2, x1     /* 返回状态：EL1h（用 SP_EL1），开中断 */
    eret
```

> 这是把 chat 里"EL0/EL1/EL2"理论落地的第一笔：内核要跑在 EL1，若被放在 EL2 就主动降权。

### 2.3 设置正确的栈（修复隐患）

```asm
el1_setup:
    ldr  x1, =stack_top
    mov  sp, x1
```

取代旧的 `mov sp, x1`（`x1=_start`），现在 `sp` 指向 RAM 内的 `stack_top`，栈再也不会长进设备区。

### 2.4 安装异常向量表

```asm
ldr  x0, =exception_vectors
msr  VBAR_EL1, x0
isb
```

`VBAR_EL1`（Vector Base Address Register）存放向量表基址，功能等同于 chat 里 x86 的 `MSR_LSTAR`——硬件据此找到异常入口。`isb`（指令同步屏障）确保写入立即生效。

### 2.5 跳入 C

```asm
bl   kernel_main
hang:
    b    hang
```

进入 C 主函数；若返回则原地死循环（正常情况下不会返回）。

---

## 3. `vectors.S` — 异常向量表与现场保存

ARM64 规定：发生任何异常，CPU 按"异常来自哪个 EL / 用哪个栈指针"自动选一个 **16 入口** 的表，每个入口 **0x80(128) 字节**，表基址 **2KB 对齐**。

```asm
.balign 0x800                /* 2KB 对齐，满足 VBAR_EL1 要求 */
exception_vectors:
    .balign 0x80
    EXCEPTION_ENTRY 0        /* 0x000 同步异常，来自 EL1 / SP_EL0 */
    ...
    .balign 0x80
    EXCEPTION_ENTRY 4        /* 0x200 同步异常，来自 EL1 / SP_EL1（内核崩溃走这） */
    ...
    EXCEPTION_ENTRY 8        /* 0x400 来自 EL0 (AArch64) */
    ...
```

16 个入口按固定顺序排布（EL1t / EL1h / EL0-64 / EL0-32 四组，每组 sync/IRQ/FIQ/SError）。我们触发的是"内核里执行未定义指令"，落在 **0x200 的同步入口（type=4）**——和 QEMU 输出 `type = 4` 完全吻合。

### 现场保存（构造 `pt_regs`）

```asm
.macro EXCEPTION_ENTRY type
    sub  sp, sp, #272                       /* 预留 34*8 字节 */
    stp  x0, x1,  [sp, #0]
    ...                                     /* 保存 x0..x30 */
    str  x30,      [sp, #240]
    add  x1, sp, #272
    str  x1, [sp, #248]                     /* 保存进入异常时的 SP */
    mrs  x1, ELR_EL1
    mrs  x2, SPSR_EL1
    stp  x1, x2, [sp, #256]                 /* 保存返回地址与状态 */
    mov  x0, sp                             /* 参数1：regs 指针 */
    mov  x1, #\type                         /* 参数2：异常类型 */
    bl   handle_exception
    b    .
.endm
```

- 这 272 字节的内存布局，正是 chat 里反复提到的 **`pt_regs`**（内核栈上的寄存器现场）。
- `ELR_EL1` = 异常返回后要继续执行的地址；`SPSR_EL1` = 当时的处理器状态。
- `x0=regs, x1=type` 是 ARM64 调用约定（前两个参数放 x0/x1），对应 C 的 `handle_exception(regs, type)`。

> 关键点：异常发生时，若当前用 `SP_EL1`（内核栈），CPU 就用这个栈，于是 `pt_regs` 被压在**内核私有栈**上——再次呼应 chat"每个线程有私有内核栈、现场存于内核栈"。

---

## 4. `kernel.c` — 串口、kprintf、异常处理

### 4.1 PL011 串口（MMIO + 状态轮询）

```c
#define UART0_DR  (*(volatile unsigned int *)(UART0_BASE + 0x00))
#define UART0_FR  (*(volatile unsigned int *)(UART0_BASE + 0x18))

void uart_putchar(char c) {
    while (UART0_FR & (1u << 5)) { }   /* 等 TXFF=0：FIFO 不满 */
    UART0_DR = (unsigned int)c;        /* 写入字符 */
}
```

- 串口芯片的寄存器被**内存映射**到 `0x09000000` 起。`FR`（标志寄存器）的 **bit5 = TXFF（发送 FIFO 满）**。
- 正确做法：先轮询 FR，只有 FIFO 不满才写 DR。旧的"直接写 DR"在 QEMU 里碰巧能跑，但真实硬件会丢字符/卡死。
- 这正是 chat 里说的 ARM64 **MMIO** 范式：读状态 → 等条件 → 写数据。

### 4.2 `kprintf`（可变参数 + 格式解析）

```c
void kprintf(const char *fmt, ...) {
    va_list ap; va_start(ap, fmt);
    for (; *fmt; fmt++) {
        if (*fmt != '%') { uart_putchar(*fmt); continue; }
        fmt++;
        switch (*fmt) {
            case 'd': /* 有符号十进制 */ ...
            case 'u': /* 无符号十进制 */
            case 'x': case 'p': /* 十六进制 */
            case 's': /* 字符串 */
            case 'c': /* 字符 */
        }
    }
    va_end(ap);
}
```

- `va_list` / `va_start` / `va_arg` / `va_end`（来自 `<stdarg.h>`）用来遍历不定数量的参数。
- AArch64 用寄存器传参（AAPCS64：前 8 个参数在 x0–x7），编译器帮我们处理 `va_arg` 的取值细节，我们只需按格式串逐个取。
- 这是内核的"调试眼睛"——Linux 的 `printk` 原理一模一样。

### 4.3 统一异常处理

```c
void handle_exception(struct pt_regs *regs, int type) {
    kprintf("\n!!! Kernel Exception !!!\n");
    kprintf("type = %d\n", type);
    kprintf("PC   = 0x%x\n", regs->pc);
    ...
    while (1) {}
}
```

打印异常类型、PC（出问题的指令地址）、SP、寄存器，然后永久停机。这样内核"死得明白"。

### 4.4 主函数里的故意崩溃演示

```c
__asm__ volatile (".word 0x00000000");   /* udf #0：未定义指令 */
```

`0x00000000` 是一条**未定义指令**，执行它会触发同步异常，从而验证整条异常链路。这也是为什么 QEMU 输出里 `PC = 0x400016b0` 正是这条指令的地址。

---

## 5. 编译与运行

所有命令都在本文件夹（`phase0/`）内执行。前置工具：`aarch64-elf-gcc`、`aarch64-elf-as`、`qemu-system-aarch64`。

```bash
# 1) 汇编启动代码与异常向量表
aarch64-elf-as boot.S   -o boot.o
aarch64-elf-as vectors.S -o vectors.o

# 2) 编译 C 主程序（独立环境，不依赖系统库）
aarch64-elf-gcc -c kernel.c -o kernel.o -std=gnu99 -ffreestanding -O2 -Wall -Wextra

# 3) 链接成内核镜像 kernel.elf（使用本文件夹的 linker.ld）
aarch64-elf-gcc -T linker.ld -o kernel.elf -ffreestanding -nostdlib boot.o vectors.o kernel.o -lgcc

# 4) 在 QEMU virt 上运行（触发未定义指令后进入异常处理器并打印现场）
qemu-system-aarch64 -M virt -cpu cortex-a53 -nographic -kernel kernel.elf
```

- 链接时的 `LOAD segment with RWX permissions` 警告可忽略（尚未开 MMU）。
- macOS 无 `timeout`，可用后台方式运行固定时长后结束：
  ```bash
  qemu-system-aarch64 -M virt -cpu cortex-a53 -nographic -kernel kernel.elf &
  QPID=$!; sleep 3; kill $QPID
  ```
- 预期输出（末行后内核停机）：
  ```
  Hello ARM64 Bare-Metal!
  GeOS Phase 0: exception vectors + kprintf ready.
  About to trigger an undefined instruction...
  !!! Kernel Exception !!!
  type = 4
  PC   = 0x400016b0
  SP   = 0x40011800
  System halted.
  ```

## 6. 验证结果（与预期一致）

```
Hello ARM64 Bare-Metal!
GeOS Phase 0: exception vectors + kprintf ready.
About to trigger an undefined instruction...
!!! Kernel Exception !!!
type = 4              ← 来自 EL1 / SP_EL1 的同步异常
PC   = 0x400016b0     ← 未定义指令的地址
SP   = 0x40011800     ← 栈在 RAM 内（stack_top 附近）
System halted.
```

至此，GeOS 拥有：安全的内核栈、可用的异常向量表（崩溃可诊断）、按状态的串口驱动、`kprintf`。它是后续所有 Phase 的脚手架。
