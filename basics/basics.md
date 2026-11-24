# GeOS 基础篇详解：能打印 "Hello" 的最小 ARM64 裸机内核

> 这是一切的起点——chat 里最后一个能跑的版本。它只做一件事：在 QEMU `virt` 上通过串口打印两行字。
> 我们故意把它保留得"朴素且带隐患"，因为**对照 Phase 0 看它改了什么、为什么改**，才是最有效的学习。

---

## 0. 它到底做了什么

```
上电 → 所有 CPU 核心开始执行 _start → 只留 0 号核心 → 设栈 → 跳 kernel_main
     → kernel_main 把字符逐个写进串口数据寄存器 → 终端出现两行字
```

没有内存管理、没有异常、没有调度。它是"操作系统种子"，也是 Phase 0 的输入。

---

## 1. `boot.S` — 最早执行的汇编

### 1.1 多核 parking

```asm
mrs     x1, mpidr_el1
and     x1, x1, #3
cbz     x1, core_zero
hang:
    wfe
    b       hang
```

- QEMU `virt` 是**多核**虚拟机，上电瞬间所有核心（core）同时开始执行 `_start`。
- `mpidr_el1` 是系统寄存器，里面存着"我是哪个核心"，低 2 位就是核心编号（0/1/2/3）。
- `and x1, x1, #3` 把编号抠出来；`cbz x1, core_zero` 意思是"如果是 0 号核心就跳去 `core_zero` 干活，否则……"。
- 非 0 号核心执行 `wfe`（Wait For Event，低功耗休眠）后 `b hang` 死循环——这就是 **parking（停车）**：闲着别捣乱。

> 呼应 chat：你在 `boot.S` 里一开始就埋下了多核的种子。后续阶段（SMP）会让这些休眠核心醒来参与调度。

### 1.2 设置栈（这里是隐患所在）

```asm
core_zero:
    ldr     x1, =_start
    mov     sp, x1
    bl      kernel_main
```

- C 语言调用函数、存局部变量都要用**栈（stack）**。ARM64 的栈**向下生长**（高地址 → 低地址），所以 `sp`（栈指针）必须指向一段可用的高地址内存。
- 这里把 `sp` 设成了 `_start` 的地址，也就是 `0x40080000`（QEMU `virt` 裸二进制的加载地址，RAM 起点 + 512KB）。
- **隐患**：栈向下长，就会长进 `0x40080000` **以下**的地址。虽然 `0x40000000-0x40080000` 仍在 RAM 内，但会覆盖镜像自身或后续被搬运的 DTB，且未预留空间极易溢出。更早版本 `0x40000000` 则会直接写进设备 MMIO 区。
- 这也是 Phase 0 把它改成"指向 RAM 内部预留的 `stack_top`"的原因。

### 1.3 跳入 C

```asm
    bl      kernel_main
    b       hang
```

`bl` 是"带链接的跳转"：跳到 `kernel_main` 并把返回地址存进 `x30`（LR）。`kernel_main` 正常不会返回，若返回则 `b hang` 原地死循环。

---

## 2. `kernel.c` — "驱动"串口打印

### 2.1 内存映射 I/O（MMIO）

```c
#define UART0_BASE 0x09000000
#define UART0_DR (*(volatile unsigned int *)(UART0_BASE))
```

- 在 ARM64 世界里，**没有** x86 那种专门的 `in`/`out` I/O 端口指令。所有硬件（串口、网卡、定时器……）都被"映射"到一段物理地址上，CPU 像读写普通内存一样读写它们——这就是 **MMIO**（Memory-Mapped I/O）。
- QEMU `virt` 主板上，第一块 PL011 串口芯片的数据寄存器被焊死在 `0x09000000`。
- `volatile` 极其关键：它告诉编译器"这是硬件寄存器，每一次写入都要真实发生，别自作主张优化掉"。

> 呼应 chat：这正是 chat 里说的"ARM64 没有魔法显存 0xB8000，一切都是普通指针"——你对着一个内存地址赋值，就真把数据送进了硬件。

### 2.2 暴力发送一个字符

```c
void uart_putchar(char c) {
    UART0_DR = c;
}
```

- 直接把字符的 ASCII 码写进数据寄存器，串口芯片就会把它转成电信号发出去。
- **隐患**：没有检查串口是否"忙"。真实硬件的发送 FIFO 可能已满，这时硬写会丢字符甚至卡死。QEMU 的 FIFO 几乎总是空的，所以碰巧能跑。Phase 0 改成"先轮询 `FR` 状态寄存器，等 FIFO 有空位再写"。

### 2.3 打印字符串

```c
void uart_print(const char *str) {
    while (*str != '\0') {
        uart_putchar(*str);
        str++;
    }
}
```

- 朴素到不能再朴素：逐字符发送，直到遇到字符串结束符 `\0`。
- 注意它**不支持**格式化（`%d`、`%x` 都没有）。想打印一个数字？做不到。这正是 Phase 0 要补的 `kprintf`。

---

## 3. `linker.ld` — 内存布局的"施工图纸"

```ld
. = 0x40080000;
.text : {
    *(.text.boot)
    *(.text)
}
```

- 编译器产出一堆零散机器码，链接脚本决定它们摆在物理内存的什么位置。
- `. = 0x40080000` 告诉链接器："假设代码从 RAM 起点 + 512KB（QEMU `virt` 裸二进制约定）开始"。QEMU `-kernel kernel.bin` 会把扁平二进制放到该地址。
- `*(.text.boot)` 强制把 `boot.S` 的启动代码放在**文件最前面**。因为 QEMU 启动后直接把 CPU 指向 `0x40080000`（镜像首字节），那里必须是 `_start`，否则就崩。
- `.rodata` / `.data` / `.bss` 依次是只读数据、已初始化数据、未初始化数据。这里 `.bss` 没预留栈（对比 Phase 0 的版本），再次印证栈是用 `.bss` 之外另留的。

---

## 4. 与 chat 理论的对照

| chat 学到的概念 | 在这个基础内核里的体现 |
|---|---|
| ARM64 没有 VGA 文本模式，只有 MMIO | 串口靠写 `0x09000000` 这个内存地址 |
| 异常级别 EL0/EL1 | 内核整体跑在 EL1（被 QEMU 加载进来） |
| AArch64 用寄存器传参（x0-x7） | 这里还没用到，Phase 0 的 `kprintf`/`handle_exception` 才会用 |
| 多核启动 | `boot.S` 里用 `mpidr_el1` 做 parking |

## 5. 编译与运行

所有命令都在本文件夹（`basics/`）内执行。前置工具：`aarch64-elf-gcc`、`aarch64-elf-as`、`qemu-system-aarch64`（均已安装）。

### Windows (PowerShell / CMD)
```powershell
aarch64-elf-gcc -g -c boot.S -o boot.o
aarch64-elf-gcc -c kernel.c -o kernel.o -g -std=gnu99 -ffreestanding -O0 -Wall -Wextra
aarch64-elf-gcc -g -T linker.ld -o kernel.elf -ffreestanding -nostdlib boot.o kernel.o -lgcc
aarch64-elf-objcopy -O binary kernel.elf kernel.bin
qemu-system-aarch64 -M virt -cpu cortex-a53 -nographic -kernel kernel.bin
```

### macOS / Linux
```bash
# 1) 汇编启动代码
aarch64-elf-gcc -g -c boot.S -o boot.o

# 2) 编译 C 主程序（独立环境，不依赖系统库）
aarch64-elf-gcc -c kernel.c -o kernel.o -g -std=gnu99 -ffreestanding -O0 -Wall -Wextra

# 3) 链接成内核镜像 kernel.elf，再剥为扁平二进制 kernel.bin
aarch64-elf-gcc -g -T linker.ld -o kernel.elf -ffreestanding -nostdlib boot.o kernel.o -lgcc
aarch64-elf-objcopy -O binary kernel.elf kernel.bin

# 4) 在 QEMU virt 上运行，-nographic 把串口输出重定向到当前终端
qemu-system-aarch64 -M virt -cpu cortex-a53 -nographic -kernel kernel.bin
# 或 make qemu
```

- 第 3 步链接时若有 `LOAD segment with RWX permissions` 警告，**可忽略**——本阶段还没开 MMU / 页表权限，不影响运行。
- macOS 上没有 `timeout` 命令：想让 QEMU 自动退出，可用后台运行后手动结束，例如：
  ```bash
  qemu-system-aarch64 -M virt -cpu cortex-a53 -nographic -kernel kernel.bin &
  QPID=$!; sleep 3; kill $QPID
  ```
  正常运行时直接 `Ctrl+A` 然后按 `x` 可退出 QEMU。
- 预期输出：
  ```
  Hello ARM64 Bare-Metal!
  Look, no magic memory, just standard pointers.
  ```

## 6. 它的局限（= Phase 0 要解决的）

1. **栈危险**：`sp = _start` 会让栈长进设备区（§1.2）。
2. **无异常向量表**：一旦发生除零/野指针/将来任何中断，CPU 跑飞，QEMU 静默卡死，毫无线索。
3. **无状态轮询的串口驱动**：真实硬件上可能丢字符（§2.2）。
4. **无格式化输出**：调试后续的内存管理器时寸步难行（§2.3）。

这四个缺口，正是 `../phase0/` 所修复的。建议把本文件夹和 `phase0/` 对照着读。
