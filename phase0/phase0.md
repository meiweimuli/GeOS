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

### 2.2 EL2→EL1 降权（逐行）

**为什么要降权**：ARM 有 4 个异常级别——EL0 用户态 / **EL1 内核态** / EL2 虚拟机监控 / EL3 安全固件。
GeOS 内核设计跑在 **EL1**：EL1 才有操作系统要的全部特权（MMU、中断、系统寄存器），
而 EL2 是给"hypervisor（虚拟机监控器）"用的，权限模型与寄存器集合都不一样。
QEMU `-kernel` 启动时**可能从 EL1 直接开始，也可能从 EL2 开始**（随 QEMU 版本/参数而变），
所以内核必须两种情况都处理：发现自己停在 EL2 就主动降回 EL1。

```asm
mrs  x0, CurrentEL          /* 读当前异常级别 */
cmp  x0, #0x8
b.eq drop_to_el1            /* 是 EL2 → 去降权 */
b    el1_setup              /* 是 EL1 → 直接初始化 */
```
- `CurrentEL[3:2]`：硬件把"当前 EL 号 × 4"编码在这里——`0x4`=EL1、`0x8`=EL2。
  为什么放 [3:2] 而非最低位：这是硬件约定，读出来用 0x4/0x8 直接比较即可。
- 只写"假设 EL1"会在 EL2 启动的 QEMU 上失败；只写"假设 EL2"则在 EL1 启动时
  `eret` 降到一个不存在的级别——所以**先判断再分流**。

**降权 = 一次"受控的异常返回"**。CPU 不允许软件随意改 EL，唯一途径是 `eret` 从高 EL
返回低 EL。`eret` 原子地做两件事：
- `PC ← ELR_EL2`（回 EL1 后从哪个地址继续执行）；
- `PSTATE ← SPSR_EL2`（回 EL1 后处于哪个 EL、用哪个栈、开不开中断）。

所以降权流程 = **先配好 ELR_EL2 和 SPSR_EL2，再 `eret`**。逐条看：

```asm
drop_to_el1:
    /* 1) HCR_EL2.RW=1：让 EL1 以 AArch64（64 位）运行 */
    mov  x1, #(1 << 31)
    msr  HCR_EL2, x1
```
- `HCR_EL2`（Hypervisor Configuration Register）是 EL2 的控制寄存器，bit31 = `RW`。
  `RW=1`：低一层的 EL1 使用 AArch64；`RW=0`：EL1 是 AArch32。
  **不设这一步：`eret` 到 EL1 后 CPU 按 32 位解释指令，64 位内核直接崩**。

```asm
    /* 2) ELR_EL2 = el1_setup：降权后要继续执行的地址 */
    adr  x1, el1_setup
    msr  ELR_EL2, x1
```
- `ELR_EL2`（Exception Link Register）是 `eret` 的目标 PC。`adr` 取 `el1_setup` 的地址
  （PC 相对、位置无关）。**配错：eret 跳到错误地址，直接跑飞**。

```asm
    /* 3) SPSR_EL2 = 0x5：返回状态 = EL1h（AArch64 + EL1 + 用 SP_EL1 + 开中断） */
    mov  x1, #0x5
    msr  SPSR_EL2, x1
```
- `SPSR_EL2`（Saved Program Status Register）是 `eret` 后写入 PSTATE 的状态快照。
  `0x5 = 0b0101`，逐位拆：
  | SPSR 位 | 值 | 含义 |
  |---|---|---|
  | `M[4]`（bit4） | 0 | AArch64 指令集 |
  | `M[3:2]`（bit3:2） | `01` | 目标级别 EL1 |
  | `M[0]`（bit0） | 1 | **EL1h**：用本 EL 专用栈 `SP_EL1`（而非 SP_EL0） |
  | DAIF（bit9:6） | 0 | 返回后**中断全开**（之后进 C 才能用定时器中断） |
- **若配成 `0x4`（EL1t，M[0]=0）会怎样**：用 `SP_EL0` 当内核栈——而 SP_EL0 是留给用户态的，
  内核栈会被用户态换走。所以内核必须选 EL1h（用 SP_EL1）。

```asm
    /* 4) eret：真正跳回 EL1 的 el1_setup */
    eret
```
- `eret`（Exception Return）原子完成：`PC=ELR_EL2`、`PSTATE=SPSR_EL2`。
  执行后 PC 停在 `el1_setup`，已处于 EL1、用 SP_EL1、中断开启。

**降权前后状态对比**：
| 项 | eret 前（EL2） | eret 后（EL1） |
|---|---|---|
| EL | 2 | 1 |
| PC | `drop_to_el1` 内部 | `el1_setup` |
| SP | EL2 栈 | SP_EL1 |
| 指令集 | AArch64 | AArch64（由 HCR.RW 保证） |
| 中断 | 屏蔽中 | 开启（SPSR.DAIF=0） |

> **为什么不能直接跑在 EL2**：EL2 的语义是为虚拟化设计的——权限模型、系统寄存器集合、
> 异常模型都与 EL1 不同；把内核跑在 EL2 上，许多 EL1 寄存器不可访问、行为不标准，
> 且无法做成"用户态 EL0 + 内核 EL1"的经典划分。降到 EL1 才是内核的"正统位置"。
>
> **进阶（phase2 起）**：内核要用虚拟定时器，降权时还需配 `CNTHCTL_EL2`（放行 EL1 访问
> `CNTVCT/CNTV_TVAL`，否则访问 trap 回 EL2）与 `CNTVOFF_EL2`——见 `phase5/boot.S` 的
> 完整降权段，字段功能见 KNOWLEDGE.md 1.2.3。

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
aarch64-elf-gcc -g -c boot.S -o boot.o
aarch64-elf-gcc -g -c vectors.S -o vectors.o
aarch64-elf-gcc -c kernel.c -o kernel.o -g -std=gnu99 -ffreestanding -O0 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -g -T linker.ld -o kernel.elf -ffreestanding -nostdlib boot.o vectors.o kernel.o -lgcc
aarch64-elf-objcopy -O binary kernel.elf kernel.bin
qemu-system-aarch64 -M virt -cpu cortex-a53 -nographic -kernel kernel.bin
```

### macOS / Linux
```bash
aarch64-elf-gcc -g -c boot.S -o boot.o
aarch64-elf-gcc -g -c vectors.S -o vectors.o
aarch64-elf-gcc -c kernel.c -o kernel.o -g -std=gnu99 -ffreestanding -O0 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -g -T linker.ld -o kernel.elf -ffreestanding -nostdlib boot.o vectors.o kernel.o -lgcc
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
