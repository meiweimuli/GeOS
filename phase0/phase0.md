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
轮询 `FR(bit5=TXFF)` 再写 `DR`，`kprintf` 支持 `va_list` 与 `%d/%u/%x/%p/%s/%c`。

### 4.2 `decode_ec`（本阶段勘误）
之前误用 AArch32 的 EC（例如把 `SVC` 写成 `0x11`），现已按 ARM DDI 0487 更正为 AArch64：
`0x00 Unknown / 0x15 SVC(AArch64) / 0x24 Data Abort(lower) / 0x25 Data Abort(same) / 0x20/0x21 IAbort / 0x30-0x35 Breakpoint/Step/Watchpoint / 0x3C BRK` 等。

### 4.3 完整 `handle_exception`
```c
void handle_exception(struct pt_regs *regs, int type) {
    mrs esr_el1, far_el1; ec=(esr>>26)&0x3F;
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
