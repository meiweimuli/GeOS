# ARM64（AArch64）指令集架构完全指南

> 本文是纯知识性文档，与任何具体项目无关，系统讲解 ARM64/AArch64 指令集架构的寄存器模型、指令编码、各类指令语义、寻址方式、内存模型、异常级与 ABI 调用约定。
> 阅读前提：了解计算机体系结构基础（寄存器、内存、栈、中断）与一种汇编语言的阅读经验。文中示例使用 GNU as（gas）语法的 AArch64 汇编；不同汇编器（LLVM、ARM 官方 armasm）在伪指令与语法糖上略有差异，会在相应位置说明。
> 本文默认对象是 ARMv8-A / ARMv9-A 的 AArch64 执行状态，小端（little-endian）。涉及 ARMv8.x 扩展（LSE、PAuth、MTE、SVE 等）时会明确标注其引入版本。

---

## 目录

1. [概述](#1-概述)
2. [寄存器模型](#2-寄存器模型)
3. [指令编码基础](#3-指令编码基础)
4. [操作数、寻址方式与立即数](#4-操作数寻址方式与立即数)
5. [数据处理：算术与逻辑](#5-数据处理算术与逻辑)
6. [位域、移位与扩展](#6-位域移位与扩展)
7. [乘法、除法与乘加](#7-乘法除法与乘加)
8. [条件与比较](#8-条件与比较)
9. [加载与存储](#9-加载与存储)
10. [分支与流程控制](#10-分支与流程控制)
11. [浮点指令](#11-浮点指令)
12. [SIMD 与 NEON](#12-simd-与-neon)
13. [原子、独占访问与内存模型](#13-原子独占访问与内存模型)
14. [系统指令与异常级](#14-系统指令与异常级)
15. [系统寄存器](#15-系统寄存器)
16. [汇编语法与伪指令](#16-汇编语法与伪指令)
17. [ABI 与调用约定](#17-abi-与调用约定)
18. [常见代码模式](#18-常见代码模式)
19. [常见陷阱](#19-常见陷阱)
20. [附录：速查表](#20-附录速查表)
21. [参考](#21-参考)

---

## 1. 概述

### 1.1 AArch64 与 AArch32

ARM 架构从 ARMv8-A 开始引入两个独立的执行状态：

| 执行状态 | 指令宽度 | 通用寄存器 | 简称 |
| --- | --- | --- | --- |
| AArch64 | 固定 32 位 | 31 个 64 位 | ARM64 |
| AArch32 | 32 位（含 Thumb-2 16/32 位混合） | 16 个 32 位 | ARM32 |

AArch32 向后兼容 ARMv7 的 ARM/Thumb 指令集；AArch64 则是**全新设计**，与 AArch32 不共享指令编码，但共享内存模型、异常模型与部分系统寄存器语义。CPU 上电后处于哪个状态由配置决定，运行中一般不做状态切换。

本文只讲 **AArch64**，因为它是现代服务器、移动端与裸机固件的主流状态。

### 1.2 AArch64 的设计特点

1. **定长指令**：所有指令固定 4 字节（32 位），自然对齐到 4 字节边界。取指、译码简单，便于流水线。
2. **寄存器丰富**：31 个通用寄存器 + 独立的零寄存器，缓解寄存器压力。
3. **加载/存储架构（load/store architecture）**：算术逻辑指令只操作寄存器，内存访问必须通过专门的加载/存储指令。
4. **弱内存序（weakly ordered）**：普通内存访问允许重排，需要显式屏障或 acquire/release 语义来约束。
5. **无标志位累加**：算术指令默认不写状态标志，需要时用带 `S` 后缀的形式（如 `ADDS`）。
6. **无条件执行**：绝大多数指令不能像 AArch32 那样带条件码执行，改用条件选择（`CSEL`）与条件分支。
7. **立即数受限**：32 位定长编码下立即数位数有限，大常数需用 `MOVZ/MOVK` 多条指令拼装，或从常量池加载。

### 1.3 指令命名习惯

| 后缀/前缀 | 含义 | 示例 |
| --- | --- | --- |
| `S` | 更新 NZCV 标志 | `ADDS`、`SUBS`、`ANDS` |
| `B`/`H`/`W`/`X` | 操作数宽度：8/16/32/64 位 | `LDRB`、`LDRH`、`LDR`（W/X） |
| `F` | 标量浮点（floating-point） | `FADD`、`FMUL`、`FCMP` |
| `C` | 条件（conditional） | `CSEL`、`CCMP` |
| `L`/`A` | release / acquire 内存序 | `STLR`、`LDAR` |
| `P` | 成对（pair） | `LDP`、`STP`、`CASP` |

### 1.4 指令分类总览

AArch64 指令按功能可分为若干大类，本文后续逐类展开：

| 类别 | 代表指令 |
| --- | --- |
| 算术与逻辑 | `ADD` `SUB` `AND` `ORR` `EOR` `MOV` |
| 位域与移位 | `UBFM` `SBFM` `BFM` `EXTR` `LSL` `LSR` `ASR` |
| 乘除与乘加 | `MUL` `SDIV` `UDIV` `MADD` `MSUB` `SMULL` |
| 条件与比较 | `CMP` `CMN` `TST` `CSEL` `CSET` `CCMP` |
| 加载与存储 | `LDR` `STR` `LDP` `STP` `LDUR` `STUR` |
| 分支与流程 | `B` `BL` `BR` `BLR` `RET` `CBZ` `TBZ` |
| 浮点（标量） | `FADD` `FMUL` `FDIV` `FCMP` `FCVT` |
| SIMD/NEON（向量） | `ADD` `MUL` `CMEQ` `TBL` `ZIP1` |
| 原子与内存序 | `LDXR` `STXR` `LDADD` `CAS` `DMB` `ISB` |
| 系统与异常 | `MRS` `MSR` `SVC` `HVC` `ERET` `WFI` |

---

## 2. 寄存器模型

### 2.1 通用寄存器

AArch64 有 31 个 64 位通用寄存器，编号 `X0`–`X30`。每个寄存器的低 32 位可用 `W0`–`W30` 访问：

- 写 `Wn` 会把高 32 位**清零**（zero-extend），这是与 AArch32 的重要区别。
- 读 `Wn` 只读低 32 位。
- 使用 `Wn` 的算术运算按 32 位回绕，忽略高位。

第 32 个编码（编号 31）不是普通寄存器，而是**零寄存器** `XZR`/`WZR`：读恒为 0，写被丢弃。少数指令中编号 31 表示栈指针 `SP`（见 §2.3）。

### 2.2 程序计数器与链接寄存器

- **PC**（Program Counter，程序计数器）：不能作为普通寄存器直接读写，只能通过分支指令、`ADR`/`ADRP`、异常入口/返回间接操作。
- **LR**（Link Register，链接寄存器）：即 `X30`，`BL`/`BLR` 把返回地址写入它；`RET` 默认从它返回。它同时是普通通用寄存器，函数若还要再调用子函数，需先把 `X30` 压栈保存。

### 2.3 栈指针

`SP` 是独立的 64 位栈指针寄存器。它在不同异常级有各自的实例（`SP_EL0`、`SP_EL1`……），当前使用哪个由 `PSTATE.SP` 位选择：

| 状态 | 使用 | 说明 |
| --- | --- | --- |
| EL0 | `SP_EL0` | 用户态栈 |
| EL1 且 `PSTATE.SP=0` | `SP_EL0` | 内核借用用户栈 |
| EL1 且 `PSTATE.SP=1` | `SP_EL1` | 内核栈（常态） |

**对齐要求**：只要用 `SP` 访问内存，`SP` 必须 16 字节对齐。AAPCS64 也要求所有公开接口处栈 16 字节对齐。

哪些指令能用 `SP`：

| 可用 `SP` | 不可用 `SP` |
| --- | --- |
| `ADD`/`SUB`（立即数或扩展寄存器形式） | `ADD`/`SUB`（移位寄存器形式） |
| 逻辑立即数指令 `AND`/`ORR`/`EOR`/`ANDS`（`SP` 仅可作目标） | 逻辑寄存器形式 |
| `CMP`/`CMN` 的别名 | `TST`（`ANDS` 别名）、大部分乘除、移位、位域指令 |
| 加载/存储的基址寄存器 | 加载/存储的数据寄存器 |
| `MOV SP, Xn`（= `ADD SP, Xn, #0`） | `MOV Xn, SP` 需用 `ADD Xn, SP, #0` |

### 2.4 SIMD 与浮点寄存器

32 个 128 位向量寄存器 `V0`–`V31`，可按不同宽度访问：

| 别名 | 宽度 | 用途 |
| --- | --- | --- |
| `Qn` | 128 位 | NEON 向量、部分加密指令 |
| `Dn` | 64 位 | 双精度浮点、64 位向量 |
| `Sn` | 32 位 | 单精度浮点 |
| `Hn` | 16 位 | 半精度浮点（ARMv8.2 FP16） |
| `Bn` | 8 位 | 8 位 SIMD 元素 |

同一编号的不同别名指向同一物理寄存器的低位部分。对标量 SIMD/FP 寄存器，任何小于 128 位的写（`Bn`/`Hn`/`Sn`/`Dn`）都会把高位清零。

### 2.5 特殊寄存器：PSTATE

`PSTATE` 是处理器状态集合，包含若干 1 位标志与字段，不能整体读写，只能通过 `MRS`/`MSR` 访问具名子字段或用特定指令修改：

| 字段 | 含义 |
| --- | --- |
| `N` `Z` `C` `V` | 条件标志（NZCV），见 §8 |
| `D` `A` `I` `F` | 调试、SError、IRQ、FIQ 屏蔽位 |
| `EL` | 当前异常级（只读，`CurrentEL`） |
| `SP` | 选择 `SP_EL0`/`SP_ELx`（`SPSel`） |
| `PAN` | Privileged Access Never，阻止内核访问用户内存（ARMv8.1） |
| `UAO` | User Access Override（ARMv8.2） |
| `SSBS` | Speculative Store Bypass Safe（ARMv8.5） |
| `TCO` | Tag Check Override（MTE） |
| `DIT` | Data Independent Timing（ARMv8.4） |

### 2.6 异常级专用寄存器

每个异常级有各自的 `SPSR_ELx`、`ELR_ELx`、`SP_ELx`、`VBAR_ELx` 等；异常发生时硬件自动切换。详见 §14。

---

## 3. 指令编码基础

### 3.1 定长与对齐

每条 AArch64 指令 32 位。若把 `PC` 指向未对齐地址取指，会产生 PC alignment fault。

### 3.2 顶层编码分组

指令的第 `[28:25]` 位（称为 `op0`）决定大类：

| op0（位 28:25） | 指令组 |
| --- | --- |
| `0000` | Reserved |
| `0001` | UNALLOCATED |
| `0010` | SVE（可伸缩向量扩展，ARMv8.2+） |
| `0011` | UNALLOCATED |
| `1000` `1001` | Data processing -- immediate |
| `1010` `1011` | Branches, exception generating and system instructions |
| `0100` `0110` `1100` `1110` | Loads and stores |
| `0101` `1101` | Data processing -- register |
| `0111` | Data processing -- advanced SIMD (vector) |
| `1111` | Data processing -- scalar floating-point and advanced SIMD |

记住这个分组，用反汇编器/汇编器报错定位指令格式时很有帮助。

### 3.3 字段命名约定

ARM 架构手册用统一字段名描述编码：

| 字段 | 含义 |
| --- | --- |
| `sf` | 64 位操作标志（1=64 位，0=32 位） |
| `Rd` `Rn` `Rm` | 目标、第一源、第二源寄存器号（5 位） |
| `immN` | 立即数位段 |
| `cond` | 条件码（4 位） |
| `op` `opc` | 操作码位段 |
| `shift` | 移位类型（2 位） |
| `S` | 是否写标志 |

### 3.4 编码示例：ADD

`ADD`（立即数）64 位的编码：

```
31 30 29 28      24 23 22 21        10 9    5 4    0
 sf op  S 1 0 0 0 1 0  sh   imm12      Rn     Rd
```

- 位 `[28:23]` 固定为 `100010`，位 22 是 `sh`；
- `sf=1`、`op=0`、`S=0` 得到 `ADD Xd, Xn, #imm12`；
- `op=1` 得到 `SUB`；`S=1` 得到 `ADDS`/`SUBS`；
- `sh=1` 时立即数左移 12 位。

`ADD`（移位寄存器）64 位：

```
31 30 29 28 27 26 25 24 23 22 21 20    16 15    10 9    5 4    0
 sf op  S  0  1  0  1  1  shift  0     Rm      imm6    Rn     Rd
```

`shift` 编码：`00` LSL、`01` LSR、`10` ASR、`11` 保留（在逻辑移位寄存器形式 `AND`/`ORR`/`EOR`/`ANDS` 中才表示 ROR）。

### 3.5 汇编器与反汇编器

常用工具：

```sh
aarch64-linux-gnu-as -o demo.o demo.s      # 汇编
aarch64-linux-gnu-objdump -d demo.o        # 反汇编
llvm-mc -triple=aarch64 -show-encoding      # 查看指令编码
```

`objdump -d` 输出左侧是机器码，右侧是反汇编，可用来核对编码：

```text
0:  91000400    add x0, x0, #1
4:  d65f03c0    ret
```

---

## 4. 操作数、寻址方式与立即数

### 4.1 操作数类型

AArch64 指令的操作数分为：

- 寄存器：`Xn`/`Wn`、`SP`、`XZR`/`WZR`、`Vn` 及其别名。
- 立即数：直接编码在指令中的常数。
- 移位/扩展修饰：`LSL #n`、`UXTW`、`SXTW` 等。
- 内存操作数：`[base, offset]` 形式。
- 标签/符号：分支目标、`ADR` 目标、字面量池。

### 4.2 立即数编码方式

| 类型 | 指令示例 | 范围 |
| --- | --- | --- |
| 12 位无符号，可选左移 12 | `ADD Xd, Xn, #imm12{, LSL #12}` | 0–4095，或 0–(4095<<12) |
| 9 位有符号（非缩放） | `LDUR`/`STUR` 偏移 | -256–255 |
| 16 位移动立即数 | `MOVZ`/`MOVK`/`MOVN` | 0–65535，可移位 0/16/32/48 |
| 逻辑位掩码立即数 | `AND`/`ORR`/`EOR`/`ANDS` | 由 `N:immr:imms` 编码 |
| 位域立即数 | `UBFM`/`SBFM`/`BFM` | `immr`、`imms` |
| 移位量 | `LSL`/`LSR`/`ASR` 立即数形式 | 0–63（X）或 0–31（W） |

### 4.3 逻辑位掩码立即数

`AND`/`ORR`/`EOR`/`ANDS` 的立即数不是任意值，而是一个**由循环重复的连续 1 串构成的位掩码**。编码用 `N:immr:imms` 三元组表示：

- 元素宽度由 `N` 和 `imms` 的高位决定（2、4、8、16、32、64 位）；
- `imms` 给出该元素内连续 1 串的长度减 1；
- `immr` 给出循环右移量。

因此合法值形如 `0xFF`、`0x00FF00FF`、`0xFFFFFFFFFFFFFFFE`（64 位里一个 0 加 63 个 1），但 **`0x1234` 不是合法逻辑立即数**，汇编器会报错。需要任意常数时用 `MOVZ`/`MOVK` 拼装，或让汇编器生成字面量池加载。

### 4.4 大常数构造

`MOVZ` 把 16 位立即数放到指定半字，其余位清零；`MOVK` 只覆盖指定半字，保留其余位；`MOVN` 把 16 位立即数取反后放入，其余位为 1。

```asm
movz x0, #0x1234              // x0 = 0x0000000000001234
movk x0, #0x5678, lsl #16     // x0 = 0x0000000056781234
movk x0, #0x9abc, lsl #32     // x0 = 0x00009abc56781234
movk x0, #0xdef0, lsl #48     // x0 = 0xdef09abc56781234
```

上述四条合起来构造 `0xdef09abc56781234`。`MOVN` 适合构造全 1 较多的常数：

```asm
movn x1, #0                   // x1 = 0xFFFFFFFFFFFFFFFF
movn w2, #0xffff              // w2 = 0xFFFF0000（对 0x0000FFFF 取反）
```

### 4.5 内存寻址方式

加载/存储指令支持以下寻址模式（以 `LDR`/`STR` 为例）：

| 模式 | 语法 | 说明 |
| --- | --- | --- |
| 基址 + 无符号偏移 | `[Xn, #imm]` | `imm` 是访问宽度的整数倍（缩放） |
| 基址 + 有符号偏移 | `[Xn, #imm]`（`LDUR`/`STUR`） | 不缩放，范围 -256–255 |
| 前索引 | `[Xn, #imm]!` | 先更新 `Xn = Xn + imm`，再访问 |
| 后索引 | `[Xn], #imm` | 先访问，再更新 `Xn = Xn + imm` |
| 基址 + 寄存器偏移 | `[Xn, Xm{, LSL #s}]` | `s` 为 0 或 log2(宽度) |
| 基址 + 扩展寄存器 | `[Xn, Wm, UXTW #s]` | 常用 `SXTW`、`UXTW`、`SXTX` |
| 字面量 | `LDR Xt, label` | PC 相对，±1MB |

### 4.6 前索引与后索引示例

```asm
ldr x0, [x1, #8]!     // x0 = *(x1 + 8); x1 += 8
ldr x0, [x1], #8      // x0 = *x1; x1 += 8
ldr x0, [x1, #-8]!    // 前索引允许负偏移
```

栈操作常用前索引实现压栈：

```asm
stp x29, x30, [sp, #-16]!    // 把 FP、LR 压栈，SP -= 16
ldp x29, x30, [sp], #16      // 弹栈，SP += 16
```

### 4.7 PC 相对寻址

`ADR` 计算 ±1MB 内的 PC 相对地址，`ADRP` 计算 ±4GB 内的页基址（4KB 页）：

```asm
adr x0, label        // x0 = label 的地址（±1MB）
adrp x0, label       // x0 = label 所在 4KB 页的基址（±4GB）
add x0, x0, :lo12:label   // 拼上页内偏移，得到完整地址
```

这是位置无关代码（PIC）与内核常用 `ADRP + ADD` 访问全局符号的标准写法。

---

## 5. 数据处理：算术与逻辑

### 5.1 加减法

| 指令 | 语义 |
| --- | --- |
| `ADD Xd, Xn, Xm` | `Xd = Xn + Xm` |
| `ADD Xd, Xn, #imm` | `Xd = Xn + imm` |
| `SUB Xd, Xn, Xm` | `Xd = Xn - Xm` |
| `ADDS`/`SUBS` | 同上，并写 NZCV |
| `ADC Xd, Xn, Xm` | `Xd = Xn + Xm + C`（带进位加） |
| `SBC Xd, Xn, Xm` | `Xd = Xn - Xm - 1 + C`（带借位减） |
| `ADCS`/`SBCS` | 带标志版本 |
| `NEG Xd, Xm` | `Xd = -Xm`（`SUB Xd, XZR, Xm` 别名） |
| `NGCS Xd, Xm` | `Xd = -Xm - 1 + C` |

`ADC`/`SBC` 用于多字（大整数）加减：低位用 `ADDS`/`SUBS`，高位用 `ADC`/`SBC` 传递进位。

```asm
// 128 位加法：x1:x0 += x3:x2
adds x0, x0, x2
adc  x1, x1, x3
```

### 5.2 逻辑运算

| 指令 | 语义 |
| --- | --- |
| `AND Xd, Xn, Xm` | 按位与 |
| `ORR Xd, Xn, Xm` | 按位或 |
| `EOR Xd, Xn, Xm` | 按位异或 |
| `BIC Xd, Xn, Xm` | 按位与（`Xn & ~Xm`） |
| `ORN Xd, Xn, Xm` | `Xn` 与 `~Xm` 的按位或 |
| `EON Xd, Xn, Xm` | `Xn ^ ~Xm` |
| `ANDS` | 按位与并写 NZCV |
| `MVN Xd, Xm` | `~Xm`（`ORN Xd, XZR, Xm` 别名） |

### 5.3 移动

`MOV` 是伪指令，按操作数类型展开为不同真实指令：

| 写法 | 真实指令 |
| --- | --- |
| `MOV Xd, Xm` | `ORR Xd, XZR, Xm` |
| `MOV SP, Xn` | `ADD SP, Xn, #0` |
| `MOV Xd, SP` | `ADD Xd, SP, #0` |
| `MOV Xd, #imm` | `MOVZ`/`MOVN`，或 `ORR` 逻辑立即数 |

### 5.4 移位与旋转（寄存器内）

AArch64 没有独立的寄存器移位指令；移位通常作为算术指令的**修饰符**出现，或使用别名：

```asm
add x0, x1, x2, lsl #3     // x0 = x1 + (x2 << 3)
and x3, x4, x5, lsr #2     // x3 = x4 & (x5 >> 2)
```

`LSL`/`LSR`/`ASR` 立即数形式是位域指令（`UBFM`/`SBFM`）的别名；`ROR Xd, Xn, #s` 是 `EXTR Xd, Xn, Xn, #s` 的别名。寄存器移位量用 `LSLV`/`LSRV`/`ASRV`/`RORV`。

### 5.5 位计数与字节序

| 指令 | 语义 |
| --- | --- |
| `CLZ Xd, Xn` | 统计前导零个数 |
| `CLS Xd, Xn` | 统计前导符号位个数 |
| `RBIT Xd, Xn` | 位序反转 |
| `REV Xd, Xn` | 字节序反转（64 位） |
| `REV16 Xd, Xn` | 每 16 位内字节反转 |
| `REV32 Xd, Xn` | 每 32 位内字节反转 |
| `REV64` | 同 `REV`（向量上下文中显式） |

`REV` 用于大小端转换；`RBIT` 与 `CLZ` 配合可求末尾零个数（`RBIT` 后 `CLZ`）。

---

## 6. 位域、移位与扩展

### 6.1 三条基本位域指令

所有位域操作都由三条基础指令及其别名实现：

| 基础指令 | 含义 |
| --- | --- |
| `UBFM Xd, Xn, #immr, #imms` | 无符号位域移动 |
| `SBFM Xd, Xn, #immr, #imms` | 有符号位域移动 |
| `BFM Xd, Xn, #immr, #imms` | 位域插入（保留目标其余位） |

其中 `immr` 是右移量，`imms` 决定保留的位宽。

### 6.2 常用别名

| 别名 | 等价基础指令 | 语义 |
| --- | --- | --- |
| `LSL Xd, Xn, #s` | `UBFM Xd, Xn, #(-s mod W), #(W-1-s)` | 逻辑左移 |
| `LSR Xd, Xn, #s` | `UBFM Xd, Xn, #s, #(W-1)` | 逻辑右移 |
| `ASR Xd, Xn, #s` | `SBFM Xd, Xn, #s, #(W-1)` | 算术右移 |
| `UBFX Xd, Xn, #lsb, #width` | `UBFM` | 提取无符号位域 |
| `SBFX Xd, Xn, #lsb, #width` | `SBFM` | 提取有符号位域 |
| `BFI Xd, Xn, #lsb, #width` | `BFM` | 插入位域 |
| `BFXIL Xd, Xn, #lsb, #width` | `BFM` | 从低位插入 |
| `UXTB Xd, Wn` | `UBFM` | 取最低字节并零扩展 |
| `SXTB Xd, Wn` | `SBFM` | 取最低字节并符号扩展 |

（`W` 表示操作数宽度：32 或 64。）

### 6.3 EXTR

`EXTR Xd, Xn, Xm, #lsb` 把 `Xn:Xm` 组成的 128 位值右移 `lsb` 位，取低 64 位写入 `Xd`。它是实现多精度移位与旋转的关键：

```asm
extr x0, x1, x1, #32    // 等价于把 x1 循环右移 32 位（ROR x0, x1, #32）
```

### 6.4 扩展修饰

在加法/减法/比较指令中，第二个源操作数可以带扩展：

| 扩展 | 含义 |
| --- | --- |
| `UXTB` | 无符号扩展字节（8→32/64） |
| `UXTH` | 无符号扩展半字（16→32/64） |
| `UXTW` | 无符号扩展字（32→64） |
| `SXTB` | 符号扩展字节 |
| `SXTH` | 符号扩展半字 |
| `SXTW` | 符号扩展字 |
| `SXTX` | 符号扩展 64 位（恒等，仅用于对齐语法） |

```asm
add x0, x1, w2, sxtw #2    // x0 = x1 + ((int64)(int32)w2 << 2)
cmp w3, w4, uxtb           // 比较 w3 与零扩展后的 w4 最低字节
```

### 6.5 按位插入示例

```asm
// 把 x0 的第 8..15 位替换为 x1 的低 8 位
bfi x0, x1, #8, #8
// 提取 x2 的第 4..11 位（8 位），零扩展到 x3
ubfx x3, x2, #4, #8
```

---

## 7. 乘法、除法与乘加

### 7.1 基础乘法

| 指令 | 语义 |
| --- | --- |
| `MUL Xd, Xn, Xm` | `Xd = Xn * Xm`（取低 64 位） |
| `MADD Xd, Xn, Xm, Xa` | `Xd = Xa + Xn * Xm` |
| `MSUB Xd, Xn, Xm, Xa` | `Xd = Xa - Xn * Xm` |
| `MNEG Xd, Xn, Xm` | `Xd = -(Xn * Xm)` |
| `SMULL Xd, Wn, Wm` | 有符号 32×32→64 位乘法 |
| `UMULL Xd, Wn, Wm` | 无符号 32×32→64 位乘法 |
| `SMADDL Xd, Wn, Wm, Xa` | 有符号 32×32+64→64 |
| `UMADDL Xd, Wn, Wm, Xa` | 无符号 32×32+64→64 |
| `SMULH Xd, Xn, Xm` | 有符号 64×64 的高 64 位 |
| `UMULH Xd, Xn, Xm` | 无符号 64×64 的高 64 位 |

`MADD`/`MSUB` 带一个累加寄存器 `Xa`，可直接用 `XZR` 作累加器实现 `MUL`。32×32→64 乘法必须用 `SMULL`/`UMULL`，不能用 `MUL Wd, Wn, Wm`（后者只保留低 32 位）。

### 7.2 除法

| 指令 | 语义 |
| --- | --- |
| `SDIV Xd, Xn, Xm` | 有符号整除（向零取整） |
| `UDIV Xd, Xn, Xm` | 无符号整除 |

除法**不产生余数**，也不设置标志。求余数需先除后乘减：

```asm
// x0 = x1 % x2（无符号）
udiv x3, x1, x2
msub x0, x3, x2, x1    // x0 = x1 - x3 * x2
```

除以零不会触发异常，而是返回 0（`UDIV`/`SDIV` 定义行为）。

### 7.3 长乘法与高精度

128 位乘法的低 64 位与高 64 位分别用 `MUL` 与 `UMULH`/`SMULH`：

```asm
// 128 位乘法：x5:x4 = x0 * x2
mul   x4, x0, x2
umulh x5, x0, x2
// x5:x4 = x0 * x2 的 128 位结果
```

### 7.4 饱和运算

饱和加减（`SQADD`/`UQADD` 等）作用于 SIMD/FP 寄存器（向量或 `B`/`H`/`S`/`D` 标量视图）；通用整数寄存器（X/W）没有饱和加减指令，若需标量饱和需手动判断溢出。

---

## 8. 条件与比较

### 8.1 条件标志 NZCV

`ADDS`/`SUBS`/`ANDS`/`CMP`/`CMN`/`TST` 等会更新 `PSTATE` 的四个标志：

| 标志 | 位 | 含义 |
| --- | --- | --- |
| `N` | 31 | 结果的最高位（负数） |
| `Z` | 30 | 结果为零 |
| `C` | 29 | 进位（加法无符号溢出）或不借位（减法） |
| `V` | 28 | 有符号溢出 |

对减法而言，`C=1` 表示**无借位**，即无符号比较 `Xn >= Xm`。

### 8.2 条件码

4 位条件码编码及含义：

| 编码 | 助记符 | 含义 | 标志 |
| --- | --- | --- | --- |
| `0000` | `EQ` | 相等 | `Z=1` |
| `0001` | `NE` | 不等 | `Z=0` |
| `0010` | `CS`/`HS` | 进位/无符号 ≥ | `C=1` |
| `0011` | `CC`/`LO` | 无进位/无符号 < | `C=0` |
| `0100` | `MI` | 负数 | `N=1` |
| `0101` | `PL` | 非负 | `N=0` |
| `0110` | `VS` | 有符号溢出 | `V=1` |
| `0111` | `VC` | 无有符号溢出 | `V=0` |
| `1000` | `HI` | 无符号 > | `C=1 且 Z=0` |
| `1001` | `LS` | 无符号 ≤ | `C=0 或 Z=1` |
| `1010` | `GE` | 有符号 ≥ | `N=V` |
| `1011` | `LT` | 有符号 < | `N!=V` |
| `1100` | `GT` | 有符号 > | `Z=0 且 N=V` |
| `1101` | `LE` | 有符号 ≤ | `Z=1 或 N!=V` |
| `1110` | `AL` | 总是 | 任意 |
| `1111` | `NV` | 总是（AArch64 中同 `AL`，不再表示“从不”） | 任意 |

### 8.3 比较指令

| 指令 | 等价形式 | 语义 |
| --- | --- | --- |
| `CMP Xn, Xm` | `SUBS XZR, Xn, Xm` | 比较并设标志 |
| `CMP Xn, #imm` | `SUBS XZR, Xn, #imm` | 与立即数比较 |
| `CMN Xn, Xm` | `ADDS XZR, Xn, Xm` | 比较相反数 |
| `TST Xn, Xm` | `ANDS XZR, Xn, Xm` | 按位测试 |

### 8.4 条件选择

AArch64 没有全局条件执行，用条件选择替代：

| 指令 | 语义 |
| --- | --- |
| `CSEL Xd, Xn, Xm, cond` | `Xd = cond ? Xn : Xm` |
| `CSINC Xd, Xn, Xm, cond` | `Xd = cond ? Xn : Xm + 1` |
| `CSINV Xd, Xn, Xm, cond` | `Xd = cond ? Xn : ~Xm` |
| `CSNEG Xd, Xn, Xm, cond` | `Xd = cond ? Xn : -Xm` |
| `CINC Xd, Xn, cond` | `cond ? Xn+1 : Xn` |
| `CINV Xd, Xn, cond` | `cond ? ~Xn : Xn` |
| `CNEG Xd, Xn, cond` | `cond ? -Xn : Xn` |
| `CSET Xd, cond` | `cond ? 1 : 0` |
| `CSETM Xd, cond` | `cond ? -1 : 0`（全 1 或 0） |

```asm
// if (x0 > x1) x2 = x0; else x2 = x1;  即求最大值
cmp x0, x1
csel x2, x0, x1, gt
```

### 8.5 条件比较

`CCMP`/`CCMN` 在满足条件时执行比较，否则直接把 NZCV 设为给定值，常用于多条件组合：

```asm
// if (x0 == 0 && x1 == 0) ...
cmp  x0, #0
ccmp x1, #0, #0, eq    // 若 EQ，则比较 x1 与 0；否则 NZCV = 0
b.eq all_zero
```

`ccmp` 的第三个操作数 `#0` 是"条件不成立时"要写入的 NZCV 值。

### 8.6 条件分支

`B.cond label` 按条件跳转，范围 ±1MB。常用组合见 §10。

---

## 9. 加载与存储

### 9.1 基本加载/存储

| 指令 | 宽度 | 语义 |
| --- | --- | --- |
| `LDRB`/`STRB` | 8 位 | 加载/存储字节 |
| `LDRH`/`STRH` | 16 位 | 半字 |
| `LDR`/`STR Wt` | 32 位 | 字 |
| `LDR`/`STR Xt` | 64 位 | 双字 |
| `LDRSB`/`LDRSH` | 8/16 位 | 加载并**符号**扩展到 32/64 位 |
| `LDRSW` | 32 位 | 加载并符号扩展到 64 位 |
| `LDUR`/`STUR` | 任意 | 不缩放的有符号 9 位偏移 |

`LDR` 的寄存器形式根据目标寄存器宽度决定访问宽度：`LDR Wt, [Xn]` 读 32 位，`LDR Xt, [Xn]` 读 64 位。

### 9.2 偏移范围

| 形式 | 编码 | 范围（64 位访问） | 范围（32 位访问） |
| --- | --- | --- | --- |
| 无符号偏移 | imm12，缩放 | 0–32760（步长 8） | 0–16380（步长 4） |
| 有符号偏移（`LDUR`/`STUR`） | imm9，不缩放 | -256–255 | -256–255 |
| 前/后索引 | imm9，不缩放 | -256–255 | -256–255 |
| 寄存器偏移 | 寄存器 + 可选移位 | 移位 0 或 3 | 移位 0 或 2 |

无符号偏移超出范围时，汇编器会报错；改用 `LDUR`/`STUR` 或先算出地址。

### 9.3 成对加载/存储

`LDP`/`STP` 一次访问两个寄存器，常用于保存/恢复寄存器对：

```asm
stp x29, x30, [sp, #-16]!
ldp x29, x30, [sp], #16
```

偏移是 imm7，按访问宽度缩放（64 位步长 8，范围 -512–504；32 位步长 4，范围 -256–252）。也支持前/后索引。`LDNP`/`STNP` 是"非临时（non-temporal）"提示版本，暗示数据不会很快被重用，用于流式访问。

### 9.4 字面量加载

`LDR Xt, label` 从 PC 相对的字面量池加载，范围 ±1MB：

```asm
ldr x0, =0x123456789abcdef0    // 汇编器生成字面量池 + 加载
```

`=值` 语法让汇编器自动选择 `MOVZ/MOVK` 或字面量池（`ldr x0, =值` 生成字面量池条目）。若要位置无关地访问外部符号，应使用 GOT（`adrp x0, :got:symbol` + `ldr x0, [x0, :got_lo12:symbol]`）。

### 9.5 独占访问与原子

见 §13。

### 9.6 内存访问权限与对齐

- 未对齐访问：普通内存上，部分指令允许未对齐访问（取决于 `SCTLR.A` 与内存属性）。`LDXR`/`STXR` 等独占访问要求自然对齐，否则产生 alignment fault。
- 设备内存（Device memory）通常不允许未对齐访问，且访问顺序受内存属性约束。

### 9.7 预取

| 指令 | 含义 |
| --- | --- |
| `PRFM pldl1keep, [Xn]` | 预取到 L1，数据可能被多次使用 |
| `PRFM pldl1strm, [Xn]` | 预取到 L1，流式（用一次） |
| `PRFM pstl1keep, [Xn]` | 预取写（准备写） |

预取是**提示**，不改变架构可见状态，也不产生异常。

---

## 10. 分支与流程控制

### 10.1 无条件分支

| 指令 | 语义 | 范围 |
| --- | --- | --- |
| `B label` | 直接跳转 | ±128MB |
| `BL label` | 跳转并把返回地址写入 `X30` | ±128MB |
| `BR Xn` | 跳转到寄存器中的地址 | 任意 |
| `BLR Xn` | 跳转并写 `X30` | 任意 |
| `RET {Xn}` | 返回，默认 `RET X30` | 任意 |

`B`/`BL` 的目标是 PC 相对的 26 位有符号偏移（左移 2 位，即 4 字节对齐），范围 ±128MB。`BR`/`BLR`/`RET` 使用绝对地址，需要 `BTI` 检查时目标须是合法的分支目标。

### 10.2 条件分支

| 指令 | 条件 | 范围 |
| --- | --- | --- |
| `B.cond label` | NZCV 条件 | ±1MB |
| `CBZ Xn, label` | `Xn == 0` | ±1MB |
| `CBNZ Xn, label` | `Xn != 0` | ±1MB |
| `TBZ Xn, #bit, label` | 第 `bit` 位为 0 | ±32KB |
| `TBNZ Xn, #bit, label` | 第 `bit` 位为 1 | ±32KB |

`CBZ`/`CBNZ` 直接测试寄存器，不依赖 NZCV；`TBZ`/`TBNZ` 测试单个位，位号 0–63（64 位寄存器）。

### 10.3 函数调用序列

```asm
// 被调用者入口
foo:
    stp x29, x30, [sp, #-16]!    // 保存 FP、LR
    mov x29, sp                  // 建立帧指针
    ...
    ldp x29, x30, [sp], #16      // 恢复
    ret

// 调用者
    bl foo
```

### 10.4 比较并跳转的组合

```asm
// if (x0 == x1) goto equal;
cmp x0, x1
b.eq equal

// while (x0 != 0) { ... }
loop:
    cbz x0, done
    ...
    b loop
done:
```

### 10.5 间接跳转与跳转表

```asm
// switch 跳转表（简化）
adrp x1, table
add  x1, x1, :lo12:table
ldr  x2, [x1, x0, lsl #3]    // 读表项
br   x2
```

### 10.6 异常生成指令

| 指令 | 目标 | 用途 |
| --- | --- | --- |
| `SVC #imm16` | 同步异常到更高异常级 | 系统调用 |
| `HVC #imm16` | 到 EL2 | hypervisor 调用 |
| `SMC #imm16` | 到 EL3 | 安全监控调用 |
| `BRK #imm16` | 断点到调试器 | 软件断点 |
| `HLT #imm16` | 停机 | 调试/故障 |

`SVC` 的立即数供调用者传递系统调用号（Linux 用 `X8` 传号，`SVC #0` 触发）。

---

## 11. 浮点指令

### 11.1 数据类型与精度

| 类型 | 寄存器 | 位宽 | 说明 |
| --- | --- | --- | --- |
| 半精度 | `Hn` | 16 | ARMv8.2 FP16（可选） |
| 单精度 | `Sn` | 32 | IEEE 754 binary32 |
| 双精度 | `Dn` | 64 | IEEE 754 binary64 |
| 128 位向量 | `Qn` | 128 | NEON |

AArch64 的浮点与 NEON 共享寄存器堆。标量浮点指令操作 `H`/`S`/`D` 寄存器；向量浮点操作 `Vn` 的多元素排列。

### 11.2 基本运算

| 指令 | 语义 |
| --- | --- |
| `FADD Sd, Sn, Sm` | 浮点加 |
| `FSUB` | 浮点减 |
| `FMUL` | 浮点乘 |
| `FDIV` | 浮点除 |
| `FNEG` | 取负 |
| `FABS` | 取绝对值 |
| `FSQRT` | 平方根 |
| `FMOV Sd, Sn` | 浮点移动 |
| `FMOV Xd, Dn` | 在通用寄存器与浮点寄存器间传送位模式 |
| `FCSEL Sd, Sn, Sm, cond` | 条件选择 |

### 11.3 比较

`FCMP Sn, Sm` 比较两个浮点数，把 NZCV 设为对应关系：

| 结果 | NZCV |
| --- | --- |
| 相等 | `0110`（Z=1, C=1） |
| 小于 | `1000`（N=1） |
| 大于 | `0010`（C=1） |
| 无序（NaN） | `0011`（C=1, V=1） |

浮点比较需用 `b.eq`/`b.mi`/`b.gt` 等结合无序判断，或使用 `b.vs` 检测 NaN。`FCMPE` 是带异常（invalid operation 会陷入）的版本。

### 11.4 类型转换

| 指令 | 语义 |
| --- | --- |
| `FCVT Sd, Dn` | 双→单 |
| `FCVT Dd, Sn` | 单→双 |
| `FCVTZS Xd, Sn` | 浮点→有符号整数（向零取整） |
| `FCVTZU Xd, Sn` | 浮点→无符号整数 |
| `SCVTF Sd, Xn` | 有符号整数→浮点 |
| `UCVTF Sd, Xn` | 无符号整数→浮点 |
| `FRINTN` | 就近取整 |
| `FRINTZ` | 向零取整 |
| `FRINTP` | 向上取整 |
| `FRINTM` | 向下取整 |

### 11.5 融合乘加

| 指令 | 语义 |
| --- | --- |
| `FMADD Sd, Sn, Sm, Sa` | `Sd = Sa + Sn * Sm` |
| `FMSUB` | `Sd = Sa - Sn * Sm` |
| `FNMADD` | `Sd = -Sa - Sn * Sm` |
| `FNMSUB` | `Sd = -Sa + Sn * Sm` |

融合乘加只做一次舍入，精度高于先乘后加。`FMUL` + `FADD` 与 `FMADD` 结果可能不同。

### 11.6 浮点控制

浮点舍入模式与异常使能由 `FPCR` 控制，状态在 `FPSR`。浮点异常**默认不陷入**，而是设置 `FPSR` 标志位：

| 标志 | 含义 |
| --- | --- |
| `IOC` | 无效操作 |
| `DZC` | 除零 |
| `OFC` | 上溢 |
| `UFC` | 下溢 |
| `IXC` | 不精确 |
| `IDC` | 输入非正规数 |

`FPCR` 的关键位：舍入模式（`RMode`）、`FZ`（flush-to-zero）、`DN`（default NaN）、异常使能位。

---

## 12. SIMD 与 NEON

### 12.1 向量寄存器与排列

NEON 指令对 `Vn` 寄存器操作，用**排列（arrangement）**后缀指定元素宽度与个数：

| 后缀 | 含义 | 位数 |
| --- | --- | --- |
| `8B`/`16B` | 8/16 个字节 | 64/128 |
| `4H`/`8H` | 4/8 个半字 | 64/128 |
| `2S`/`4S` | 2/4 个字 | 64/128 |
| `1D`/`2D` | 1/2 个双字 | 64/128 |

例如 `ADD V0.4S, V1.4S, V2.4S` 表示四个 32 位元素逐元素相加。

### 12.2 向量算术

| 指令 | 语义 |
| --- | --- |
| `ADD Vd.T, Vn.T, Vm.T` | 逐元素加 |
| `SUB` | 逐元素减 |
| `MUL` | 逐元素乘 |
| `MLA` | 乘加（`Vd += Vn * Vm`） |
| `MLS` | 乘减 |
| `SMAX`/`SMIN` | 有符号最大/最小 |
| `UMAX`/`UMIN` | 无符号最大/最小 |
| `ABS` | 绝对值 |
| `NEG` | 取负 |
| `SQADD`/`UQADD` | 饱和加 |
| `SQSUB`/`UQSUB` | 饱和减 |

### 12.3 向量比较

`CMEQ`、`CMGT`、`CMGE`、`CMHI`、`CMHS`、`CMTST` 等产生全 1/全 0 掩码：

```asm
cmeq v0.4s, v1.4s, v2.4s    // v0 每个元素 = (v1[i] == v2[i]) ? 0xFFFFFFFF : 0
```

### 12.4 逻辑与位操作

`AND`、`ORR`、`EOR`、`BIC`、`NOT`、`BSL`（按位选择）、`BIT`、`BIF` 等按位操作向量。`BSL` 用掩码在两个向量间选择位，常用于实现分支逻辑。

### 12.5 移位与重排

| 指令 | 语义 |
| --- | --- |
| `SHL` | 左移（立即数） |
| `USHR` | 逻辑右移 |
| `SSHR` | 算术右移 |
| `SSHL`/`USHL` | 按向量元素移位量移位 |
| `TBL` | 查表（字节级重排） |
| `EXT` | 抽取两个向量的拼接 |
| `ZIP1`/`ZIP2` | 交织 |
| `UZP1`/`UZP2` | 解交织 |
| `TRN1`/`TRN2` | 转置 |
| `REV64`/`REV32`/`REV16` | 元素内字节反转 |

### 12.6 元素移动与构造

| 指令 | 语义 |
| --- | --- |
| `DUP Vd.T, Rn` | 把通用寄存器值复制到所有元素 |
| `DUP Vd.T, Vn.Ts[index]` | 复制某个元素 |
| `INS Vd.Ts[index], Rn` | 插入通用寄存器值 |
| `UMOV Wd, Vn.Ts[index]` | 取元素到通用寄存器（零扩展） |
| `SMOV` | 取元素（符号扩展） |
| `MOVI Vd.T, #imm` | 构造常数向量 |
| `MVNI` | 构造取反常数向量 |
| `LD1`/`ST1` | 结构化加载/存储：1 个元素的结构，寄存器列表可含 1–4 个 |
| `LD2`/`ST2` | 2 元素结构，去交织到 2 个寄存器 |
| `LD3`/`ST3` | 3 元素结构，去交织到 3 个寄存器 |
| `LD4`/`ST4` | 4 元素结构，去交织到 4 个寄存器 |

`LD1` 等支持多元素结构：`ld1 {v0.4s, v1.4s}, [x0]` 从内存连续加载两个 4×32 位向量。

### 12.7 浮点向量

向量浮点指令与标量同名但操作排列：`FADD V0.4S, V1.4S, V2.4S`。`FMLA`、`FMLS`、`FMAX`、`FMIN`、`FCMEQ` 等一应俱全。

### 12.8 加密与哈希

ARMv8 加密扩展提供 AES、SHA-1/SHA-256、CRC32 指令：

| 指令 | 用途 |
| --- | --- |
| `AESE`/`AESD` | AES 加/解密轮 |
| `AESMC`/`AESIMC` | MixColumns |
| `SHA1H`/`SHA1C`/`SHA1M`/`SHA1P` | SHA-1 |
| `SHA256H`/`SHA256H2`/`SHA256SU0`/`SHA256SU1` | SHA-256 |
| `CRC32B`/`CRC32H`/`CRC32W`/`CRC32X` | CRC32 |

### 12.9 SVE 简介

SVE（Scalable Vector Extension，可伸缩向量扩展，ARMv8.2+）引入：

- 向量长度运行时可变（128–2048 位，以 128 为步长）；
- 32 个可伸缩向量寄存器 `Z0`–`Z31`；
- 16 个谓词寄存器 `P0`–`P15`，控制逐元素是否执行；
- 大量谓词化指令，如 `ADD Z0.S, P0/M, Z0.S, Z1.S`。

SVE 与 NEON 是两套不同的编码与编程模型，本文不深入展开。

---

## 13. 原子、独占访问与内存模型

### 13.1 独占访问

独占访问（exclusive access）通过一对指令实现无锁读改写：

| 指令 | 语义 |
| --- | --- |
| `LDXR Xt, [Xn]` | 独占加载，标记该地址 |
| `STXR Ws, Xt, [Xn]` | 独占存储；`Ws=0` 成功，`Ws=1` 失败 |
| `LDXP`/`STXP` | 独占访问一对寄存器（128 位） |
| `LDAXR`/`STLXR` | 带 acquire/release 语义的版本 |

典型自增：

```asm
retry:
    ldxr  w1, [x0]
    add   w1, w1, #1
    stxr  w2, w1, [x0]
    cbnz  w2, retry
```

失败时（`Ws != 0`）需重试。独占标记会在以下情况失效：其它核访问该地址、发生异常、执行了清标记的指令（如 `CLREX`）。

### 13.2 内存序指令

| 指令 | 语义 |
| --- | --- |
| `LDAR Xt, [Xn]` | 加载，acquire 语义 |
| `STLR Xt, [Xn]` | 存储，release 语义 |
| `CLREX` | 清除本核的独占标记 |

`LDAR` 保证其后的访存不会被重排到它之前；`STLR` 保证其前的访存不会被重排到它之后。它们实现 C/C++ 的 `memory_order_acquire`/`release`。

### 13.3 LSE 原子指令（ARMv8.1+）

大系统扩展（Large System Extensions，LSE）提供单指令原子操作，比 `LDXR/STXR` 循环更高效：

| 指令 | 语义 |
| --- | --- |
| `LDADD Xs, Xt, [Xn]` | `Xt = *Xn; *Xn += Xs` |
| `LDCLR` | 清除位 |
| `LDEOR` | 异或 |
| `LDSET` | 置位 |
| `LDSMAX`/`LDSMIN` | 有符号最大/最小 |
| `LDUMAX`/`LDUMIN` | 无符号最大/最小 |
| `SWP Xs, Xt, [Xn]` | 交换 |
| `CAS Xs, Xt, [Xn]` | 比较并交换：把 `[Xn]` 的旧值写回 `Xs`；若旧值等于原 `Xs`，则把 `Xt` 写入 `[Xn]` |
| `CASP` | 128 位比较并交换（一对寄存器） |

带后缀变体：`A`（acquire）、`L`（release）、`AL`（acquire+release），如 `LDADDAL`。不带后缀是 relaxed。

```asm
// 原子自增
ldadd x1, x2, [x0]    // x2 = 旧值，*x0 += x1
```

### 13.4 屏障指令

| 指令 | 语义 |
| --- | --- |
| `DMB option` | 数据内存屏障，保证屏障前的访存对其他观察者可见的顺序 |
| `DSB option` | 数据同步屏障，更强：等待屏障前的访存**完成** |
| `ISB` | 指令同步屏障，刷新流水线，使已改的系统寄存器/指令生效 |

`option` 指定共享域：

| option | 域 |
| --- | --- |
| `SY` | 全系统 |
| `OSH` | 外部共享域 |
| `NSH` | 非共享域（Non-shareable） |
| `ISH` | 内部共享域（Inner Shareable） |
| `ST`/`LD` | 只约束存储/加载 |
| `OSHST`/`ISHLD` 等 | 域 + 方向组合 |

常用：`DMB ISH`（SMP 核间）、`DSB SY`（设备/页表修改后）、`ISB`（修改系统寄存器或指令后）。

### 13.5 内存模型要点

- AArch64 是**弱序**模型：普通 `LDR`/`STR` 之间没有顺序保证，不同地址可被重排。
- 同一地址的访问保持程序序（coherence order），但需要 `LDAR`/`STLR` 或屏障建立跨地址的同步。
- `DMB` 只影响内存访问顺序，不保证指令流；`ISB` 才影响指令流。
- 修改页表、切换上下文后，通常需要 `DSB` + `ISB` 或 `TLBI` 序列。

### 13.6 页表失效指令

| 指令 | 语义 |
| --- | --- |
| `TLBI VAE1, Xt` | 按地址失效 EL1 的 TLB 项 |
| `TLBI VMALLE1` | 失效 EL1 所有 TLB 项 |
| `TLBI ASIDE1, Xt` | 按 ASID 失效 |
| `TLBI VAAE1` | 失效所有 ASID 的地址项 |

通常配合 `DSB ISH` 与 `ISB` 使用。

---

## 14. 系统指令与异常级

### 14.1 异常级（Exception Level）

| 级别 | 典型角色 | 特权 |
| --- | --- | --- |
| EL0 | 用户程序 | 最低，无特权 |
| EL1 | 操作系统内核 | 可管理内存、中断 |
| EL2 | Hypervisor | 虚拟化 |
| EL3 | 安全监控 | 安全/非安全切换 |

数值越大特权越高。异常发生时进入更高 EL；`ERET` 返回时恢复较低 EL。

### 14.2 异常类型

AArch64 的异常分四类，异常向量表的四个入口与之对应：

| 类型 | 来源 |
| --- | --- |
| Synchronous | `SVC`、数据/指令中止、对齐异常等 |
| IRQ | 普通中断 |
| FIQ | 快速中断 |
| SError | 系统错误（异步外部中止） |

### 14.3 异常向量表

`VBAR_ELx` 指向异常向量基址，必须 2KB 对齐。表含 16 个表项，每项 128 字节：

| 偏移 | 来源 | 类型 |
| --- | --- | --- |
| `0x000` | Current EL with SP0 | Synchronous |
| `0x080` | Current EL with SP0 | IRQ |
| `0x100` | Current EL with SP0 | FIQ |
| `0x180` | Current EL with SP0 | SError |
| `0x200` | Current EL with SPx | Synchronous |
| `0x280` | Current EL with SPx | IRQ |
| `0x300` | Current EL with SPx | FIQ |
| `0x380` | Current EL with SPx | SError |
| `0x400` | Lower EL using AArch64 | Synchronous |
| `0x480` | Lower EL using AArch64 | IRQ |
| `0x500` | Lower EL using AArch64 | FIQ |
| `0x580` | Lower EL using AArch64 | SError |
| `0x600` | Lower EL using AArch32 | Synchronous |
| `0x680` | Lower EL using AArch32 | IRQ |
| `0x700` | Lower EL using AArch32 | FIQ |
| `0x780` | Lower EL using AArch32 | SError |

### 14.4 异常进入与返回

异常进入时硬件自动：

1. 保存 PSTATE 到 `SPSR_ELx`；
2. 把返回地址写入 `ELR_ELx`；
3. 切换到目标 EL，屏蔽相应中断（设置 `DAIF`）；
4. 跳转到 `VBAR_ELx + 向量偏移`。

返回用 `ERET`，它从 `ELR_ELx` 恢复 PC、从 `SPSR_ELx` 恢复 PSTATE。

### 14.5 系统寄存器访问

`MRS` 读、`MSR` 写系统寄存器：

```asm
mrs x0, CurrentEL        // 读当前异常级
msr daifset, #2          // 屏蔽 IRQ（设置 I 位）
mrs x1, mpidr_el1        // 读 CPU ID
msr vbar_el1, x2         // 设置异常向量基址
```

`MSR` 的第一个操作数可以是具名 PSTATE 字段：`daifset`、`daifclr`、`spsel`、`pan`、`uao` 等。

### 14.6 等待与事件

| 指令 | 语义 |
| --- | --- |
| `WFI` | 等待中断（低功耗，中断到达唤醒） |
| `WFE` | 等待事件 |
| `SEV` | 发送事件给所有核 |
| `SEVL` | 发送事件给本核（用于循环前预置） |
| `YIELD` | 让出给其它线程（提示） |
| `NOP` | 空操作 |
| `ISB` | 指令同步屏障 |

### 14.7 其它常用系统指令

| 指令 | 语义 |
| --- | --- |
| `DC`/`IC` | 数据/指令缓存维护（`DC CVAC`、`IC IALLU` 等） |
| `AT` | 地址翻译（软件页表遍历） |
| `ESB` | 错误同步屏障 |
| `PACIA`/`AUTIA` | 指针认证（ARMv8.3） |
| `BTI` | 分支目标识别（ARMv8.5） |
| `MRS`/`MSR` | 系统寄存器读写 |

---

## 15. 系统寄存器

系统寄存器通过 `MRS`/`MSR` 访问，命名形如 `名称_ELx`。以下是常见类别（`ELx` 表示所属异常级）：

### 15.1 处理器状态与标识

| 寄存器 | 用途 |
| --- | --- |
| `CurrentEL` | 当前异常级（只读） |
| `NZCV` | 条件标志 |
| `DAIF` | 中断屏蔽位 |
| `SPSel` | 当前栈指针选择 |
| `PAN`/`UAO`/`SSBS`/`TCO`/`DIT` | 各类安全/时序控制位 |
| `MIDR_EL1` | 处理器型号 |
| `MPIDR_EL1` | 多核 CPU 标识（Aff0/Aff1/Aff2/Aff3） |
| `REVIDR_EL1` | 修订版本 |
| `ID_AA64*` | 各扩展支持情况 |

### 15.2 内存管理（EL1）

| 寄存器 | 用途 |
| --- | --- |
| `SCTLR_EL1` | 系统控制（MMU、缓存、对齐检查等） |
| `TTBR0_EL1`/`TTBR1_EL1` | 页表基址（用户/内核） |
| `TCR_EL1` | 页表配置（粒度、地址范围、属性） |
| `MAIR_EL1` | 内存属性索引 |
| `T0SZ`/`T1SZ`（在 `TCR` 内） | 地址空间大小 |
| `CONTEXTIDR_EL1` | 进程标识（ASID 之外） |

### 15.3 异常处理

| 寄存器 | 用途 |
| --- | --- |
| `VBAR_EL1`/`VBAR_EL2`/`VBAR_EL3` | 异常向量基址 |
| `ESR_EL1` | 异常综合征（原因、数据） |
| `FAR_EL1` | 出错地址 |
| `ELR_EL1` | 异常返回地址 |
| `SPSR_EL1` | 保存的 PSTATE |
| `SP_EL0`/`SP_EL1` | 各 EL 栈指针 |

### 15.4 调试与性能

| 寄存器 | 用途 |
| --- | --- |
| `MDSCR_EL1` | 调试控制 |
| `DBGBVRn_EL1`/`DBGWVRn_EL1` | 断点/观察点地址 |
| `PMCR_EL0`/`PMCCNTR_EL0` | 性能计数器控制/计数 |
| `CNTPCT_EL0` | 物理系统计数器计数值（频率由 `CNTFRQ_EL0` 给出） |
| `CNTVCT_EL0` | 虚拟计数器 |
| `CNTFRQ_EL0` | 计数器频率 |

### 15.5 线程与控制

| 寄存器 | 用途 |
| --- | --- |
| `TPIDR_EL0` | 用户态线程指针（TLS） |
| `TPIDRRO_EL0` | 用户态只读线程指针 |
| `TPIDR_EL1` | 内核线程指针 |
| `FPCR` | 浮点控制 |
| `FPSR` | 浮点状态 |

### 15.6 页表基址格式

以 4KB 页、48 位物理地址为例，`TTBR0_EL1` 位 `[47:1]` 是页表基址 `BADDR`（4KB 对齐时低 12 位为 0），位 `[0]` 是 `CnP`（Common not Private），位 `[63:48]` 是 `ASID`。页表通常四级（PGD→PUD→PMD→PTE），每级 512 项、每项 8 字节。具体分页与地址范围由 `TCR_EL1` 决定。

---

## 16. 汇编语法与伪指令

### 16.1 GNU as 语法要点

- 注释：`//` 到行尾，或 `/* ... */`；`#` 在行首也可作注释，但 `#` 也用于立即数，需小心。
- 立即数前缀：`#`，如 `mov x0, #1`。
- 寄存器：`x0`、`w0`、`v0.4s`。
- 段：`.text`、`.data`、`.bss`、`.section`。
- 符号：`.global name`、`.local name`、`label:`。
- 对齐：`.align n`、`.balign n`。
- 数据：`.byte`、`.half`、`.word`、`.quad`、`.ascii`、`.asciz`。
- 常量：`.equ NAME, value`。

### 16.2 常用伪指令

| 伪指令 | 展开/含义 |
| --- | --- |
| `MOV Xd, Xn` | `ORR Xd, XZR, Xn` |
| `MOV Xd, #imm` | `MOVZ`/`MOVN`/逻辑立即数 |
| `CMP`/`CMN`/`TST` | `SUBS`/`ADDS`/`ANDS` + `XZR` |
| `NEG` | `SUB Xd, XZR, Xm` 别名 |
| `MVN`/`NOT` | `ORN Xd, XZR, Xm` 别名（向量形式写作 `NOT`） |
| `LSL`/`LSR`/`ASR`（立即数） | 位域指令（`UBFM`/`SBFM`）别名 |
| `ROR`（立即数） | `EXTR Xd, Xn, Xn, #s` 别名 |
| `RET` | `RET X30` |
| `NOP` | `HINT #0` |
| `ADR`/`ADRP` | PC 相对地址计算 |
| `LDR Xd, =value` | 字面量池或 `MOVZ/MOVK` |
| `BTI` | 分支目标识别（ARMv8.5） |

### 16.3 重定位修饰符

链接期需要地址/偏移修饰符：

| 修饰符 | 含义 |
| --- | --- |
| `:lo12:symbol` | 符号低 12 位 |
| `:abs_g0:` 等 | 分段绝对重定位（`MOVZ`/`MOVK` 拼装） |
| `:got:` | GOT 表项 |
| `:tls:` 系列 | TLS 重定位 |

`ADRP` + `:lo12:` 是访问全局变量的标准位置无关序列。

### 16.4 内联汇编（C）

GCC/Clang 的内联汇编需声明被修改的寄存器，避免破坏 ABI：

```c
long add(long a, long b)
{
    long r;
    __asm__ volatile ("add %0, %1, %2" : "=r"(r) : "r"(a), "r"(b));
    return r;
}
```

在裸机或内核中修改系统寄存器时，`volatile` 与内存屏障语义尤其重要。

### 16.5 反汇编与编码查看

```sh
aarch64-linux-gnu-objdump -d a.out
llvm-objdump -d --mattr=+v8.1a a.out
aarch64-linux-gnu-as -alh demo.s        # 汇编同时列出编码
```

---

## 17. ABI 与调用约定

### 17.1 AAPCS64 寄存器角色

ARM 架构的过程调用标准（AAPCS64）规定：

| 寄存器 | 角色 | 保存方 |
| --- | --- | --- |
| `X0`–`X7` | 参数/返回值 | 调用者 |
| `X8` | 间接结果位置（返回大结构体） | 调用者 |
| `X9`–`X15` | 临时寄存器 | 调用者 |
| `X16`（IP0） | 过程内临时（PLT/veneer） | 调用者 |
| `X17`（IP1） | 过程内临时（PLT/veneer） | 调用者 |
| `X18` | 平台寄存器（保留） | 平台相关 |
| `X19`–`X28` | 被调用者保存 | 被调用者 |
| `X29` | 帧指针（FP） | 被调用者 |
| `X30` | 链接寄存器（LR） | 被调用者 |
| `SP` | 栈指针 | 由约定维护 |
| `V0`–`V7` | 浮点/SIMD 参数/返回值 | 调用者 |
| `V8`–`V15` | 被调用者保存（仅低 64 位） | 被调用者 |
| `V16`–`V31` | 临时寄存器 | 调用者 |

要点：

- **调用者保存**（caller-saved）：被调用者可以随意破坏，调用者若还需要需自己保存。
- **被调用者保存**（callee-saved）：被调用者若使用，必须在返回前恢复原值。
- `V8`–`V15` 只有低 64 位（`D8`–`D15`）保证保留；高 64 位可被破坏。
- `X18` 在多数平台保留给运行时（如 Android 的影子调用栈、Linux 的临时用途），可移植代码应避免使用。

### 17.2 参数传递

- 整数/指针参数依次放入 `X0`–`X7`；浮点参数放入 `V0`–`V7`。
- 整数与浮点参数**各自独立**编号，不互相占用。
- 超过寄存器数量的参数放到栈上（从 `SP` 起始，按声明顺序）。
- 返回值：整数/指针在 `X0`，浮点在 `V0`；128 位整数在 `X0:X1`。

### 17.3 结构体与聚合类型

| 大小 | 传递方式 |
| --- | --- |
| ≤16 字节 | 拆分放入 1–2 个通用寄存器 |
| >16 字节 | 调用者在栈上分配空间，把地址作为参数传递（按引用） |
| 同质浮点聚合（HFA/HVA，≤4 个浮点元素） | 放入 `V0`–`V3` |

返回大结构体时，调用者在 `X8` 传入结果缓冲区地址，被调用者返回时把该地址也放入 `X0`。

### 17.4 栈帧与对齐

- 所有公开接口处 `SP` 必须 **16 字节对齐**。
- 典型函数序言/尾声：

```asm
foo:
    stp x29, x30, [sp, #-16]!
    mov x29, sp
    // ... 若有 callee-saved 寄存器，一并保存
    ldp x29, x30, [sp], #16
    ret
```

- 变参函数（如 `printf`）需把 `V0`–`V7` 保存到寄存器保存区，并用 `va_list` 遍历。

### 17.5 寄存器宽度与调用

调用约定对 32 位参数的处理：传递 32 位值时，寄存器高 32 位内容**未定义**，被调用者只能依赖低 32 位。返回 32 位值时高 32 位未定义。

### 17.6 位置无关与 GOT

位置无关可执行文件（PIE）与共享库通过 GOT（Global Offset Table）访问全局符号：

```asm
adrp x0, :got:symbol
ldr  x0, [x0, :got_lo12:symbol]
```

`X16`/`X17` 被链接器用于 PLT 跳板，因此跨 PLT 调用会破坏它们，调用者不能假设其跨调用保留。

---

## 18. 常见代码模式

### 18.1 求最大值/最小值

```asm
// x2 = max(x0, x1)
cmp  x0, x1
csel x2, x0, x1, gt

// x3 = min(x0, x1)
cmp  x0, x1
csel x3, x0, x1, lt
```

### 18.2 绝对值（有符号）

```asm
// x1 = |x0|
cmp  x0, #0
cneg x1, x0, lt
```

### 18.3 求余数

```asm
// w0 = w1 % w2（无符号）
udiv w3, w1, w2
msub w0, w3, w2, w1
```

### 18.4 循环

```asm
// for (i = 0; i < n; i++) sum += a[i];
    mov  x0, #0          // i
    mov  x1, #0          // sum
loop:
    cmp  x0, x2          // i < n ?
    b.ge done
    ldr  x3, [x3_base, x0, lsl #3]
    add  x1, x1, x3
    add  x0, x0, #1
    b    loop
done:
```

（示例中 `x3_base` 为占位，实际应先把数组基址放入某寄存器。）

### 18.5 字符串长度

```asm
// x0 = strlen(x1)
    mov  x0, #0
loop:
    ldrb w2, [x1, x0]
    cbz  w2, done
    add  x0, x0, #1
    b    loop
done:
```

### 18.6 内存清零

```asm
// 清零 x0 起始的 x1 字节
    mov  x2, #0
loop:
    cbz  x1, done
    strb w2, [x0], #1
    sub  x1, x1, #1
    b    loop
done:
```

### 18.7 上下文切换（概念）

```asm
// 保存 callee-saved 到栈
    stp x19, x20, [sp, #-16]!
    stp x21, x22, [sp, #-16]!
    // ... 切换 SP 到新任务
    // 恢复新任务的 callee-saved
    ldp x21, x22, [sp], #16
    ldp x19, x20, [sp], #16
    ret
```

### 18.8 自旋锁（独占访问）

```asm
// 获取锁：x0 指向锁变量（0=空闲，1=占用）
    mov  w1, #1
try:
    ldaxr w2, [x0]        // acquire 加载
    cbnz  w2, try         // 已被占用，重试
    stxr  w3, w1, [x0]
    cbnz  w3, try
    // 临界区
    stlr  wzr, [x0]       // release 解锁
```

### 18.9 位操作技巧

```asm
// 判断 x0 是否为 2 的幂（x0 != 0）
sub  x1, x0, #1
tst  x0, x1
cset w2, eq               // 1 表示是 2 的幂

// 取最低置位：x1 = x0 & (-x0)
neg  x1, x0
and  x1, x1, x0

// 清除最低置位：x1 = x0 & (x0 - 1)
sub  x1, x0, #1
and  x1, x1, x0
```

### 18.10 字节序转换

```asm
// 64 位大小端互换
rev x0, x0
// 32 位
rev w0, w0
// 16 位
rev16 w0, w0
```

---

## 19. 常见陷阱

1. **`Wn` 写入清零高 32 位**：把 32 位运算误当成保留高位，导致结果与预期不符。
2. **`SP` 对齐**：`SP` 不是 16 字节对齐时访问内存会触发异常；`stp`/`ldp` 偏移也要对齐。
3. **逻辑立即数限制**：`AND x0, x0, #0x1234` 汇编失败，需改用 `MOVZ/MOVK` 或掩码。
4. **`CMP` 后的 `C` 标志方向**：减法 `C=1` 表示无借位（`Xn >= Xm`），容易记反。
5. **`ADC`/`SBC` 链的进位**：多字加减必须用 `ADCS`/`SBCS` 写标志，再用 `ADC`/`SBC` 传递，不能全部用 `ADD`/`SUB`。
6. **`XZR` 作目标丢弃结果**：`SUBS XZR, ...` 只设标志，是 `CMP` 的实现方式，但 `MOV XZR, Xn` 是空操作。
7. **`RET` 默认 `X30`**：被调用者若覆盖 `X30` 而未保存，返回地址丢失。
8. **`X18` 平台保留**：在某些平台（尤其 Android）不可当作普通临时寄存器。
9. **浮点比较的 NaN**：`FCMP` 后直接 `b.gt` 会把 NaN 判成无序，需先 `b.vs` 检测。
10. **`V8`–`V15` 只保低 64 位**：若使用 `Q8`–`Q15` 的高 64 位，必须自己保存。
11. **`LDXR`/`STXR` 循环缺少重试**：`STXR` 失败（返回非 0）必须重试，否则丢失更新。
12. **`DMB` 不等于 `DSB`**：修改页表/系统寄存器后需 `DSB` + `ISB`，仅 `DMB` 不够。
13. **未对齐的独占访问**：`LDXR`/`STXR` 要求自然对齐，否则异常。
14. **`MOV` 不是真实指令**：调试/性能分析时注意伪指令展开后的真实指令。
15. **`LDR Xt, =value` 可能生成字面量池**：在位置无关代码中需注意重定位类型。
16. **PC 不能直接读**：想取当前 PC 用 `ADR`/`ADRP`，不存在 `mov x0, pc`。
17. **条件分支范围**：`B.cond` 只有 ±1MB，`TBZ` 只有 ±32KB，超范围需先 `b` 到中间跳板。
18. **`SVC` 的立即数**：Linux 系统调用号在 `X8`，不是 `SVC` 立即数；不同操作系统约定不同。
19. **`WFI` 可能被虚假唤醒**：等待事件/中断的循环应能处理伪唤醒。
20. **内联汇编缺 clobber**：未声明被修改的寄存器，编译器可能复用而破坏数据。

---

## 20. 附录：速查表

### 20.1 寄存器

- 通用：`X0`–`X30`、`W0`–`W30`、`XZR`/`WZR`、`SP`
- 链接/帧：`X30`（LR）、`X29`（FP）
- 向量：`V0`–`V31`；别名 `Q`/`D`/`S`/`H`/`B`
- PSTATE 字段：`NZCV` `DAIF` `CurrentEL` `SPSel` `PAN` `UAO` `SSBS` `TCO` `DIT`

### 20.2 条件码

`EQ` `NE` `CS`/`HS` `CC`/`LO` `MI` `PL` `VS` `VC` `HI` `LS` `GE` `LT` `GT` `LE` `AL`

### 20.3 算术与逻辑

`ADD` `SUB` `ADC` `SBC` `NEG` `AND` `ORR` `EOR` `BIC` `ORN` `EON` `MOV` `MVN` `ADDS` `SUBS` `ANDS`

### 20.4 位域与移位

`UBFM` `SBFM` `BFM` `EXTR` `LSL` `LSR` `ASR` `ROR` `UBFX` `SBFX` `BFI` `BFXIL` `UXTB` `SXTB`

### 20.5 乘除

`MUL` `MADD` `MSUB` `MNEG` `SMULL` `UMULL` `SMULH` `UMULH` `SDIV` `UDIV`

### 20.6 条件选择

`CSEL` `CSINC` `CSINV` `CSNEG` `CINC` `CINV` `CNEG` `CSET` `CSETM` `CCMP` `CCMN`

### 20.7 加载/存储

`LDR` `STR` `LDRB` `STRB` `LDRH` `STRH` `LDRSB` `LDRSH` `LDRSW` `LDUR` `STUR` `LDP` `STP` `LDNP` `STNP` `PRFM`

### 20.8 分支

`B` `BL` `BR` `BLR` `RET` `B.cond` `CBZ` `CBNZ` `TBZ` `TBNZ` `ADR` `ADRP`

### 20.9 浮点

`FADD` `FSUB` `FMUL` `FDIV` `FNEG` `FABS` `FSQRT` `FMOV` `FCMP` `FCVT` `FCVTZS` `FCVTZU` `SCVTF` `UCVTF` `FMADD` `FMSUB` `FRINTN` `FRINTZ`

### 20.10 原子与内存序

`LDXR` `STXR` `LDXP` `STXP` `LDAXR` `STLXR` `LDAR` `STLR` `CLREX` `LDADD` `LDCLR` `LDEOR` `LDSET` `SWP` `CAS` `CASP` `DMB` `DSB` `ISB`

### 20.11 系统与异常

`MRS` `MSR` `SVC` `HVC` `SMC` `BRK` `HLT` `ERET` `WFI` `WFE` `SEV` `SEVL` `YIELD` `NOP` `TLBI` `DC` `IC` `AT` `PACIA` `AUTIA` `BTI`

### 20.12 常用系统寄存器

`CurrentEL` `NZCV` `DAIF` `SPSel` `MIDR_EL1` `MPIDR_EL1` `SCTLR_EL1` `TTBR0_EL1` `TTBR1_EL1` `TCR_EL1` `MAIR_EL1` `VBAR_EL1` `ESR_EL1` `FAR_EL1` `ELR_EL1` `SPSR_EL1` `SP_EL0` `SP_EL1` `TPIDR_EL0` `TPIDR_EL1` `FPCR` `FPSR` `CNTPCT_EL0` `CNTFRQ_EL0`

### 20.13 内存寻址速查

| 语法 | 含义 |
| --- | --- |
| `[Xn, #imm]` | 基址 + 缩放无符号偏移 |
| `[Xn, #imm]!` | 前索引 |
| `[Xn], #imm` | 后索引 |
| `[Xn, Xm, LSL #s]` | 寄存器偏移 |
| `[Xn, Wm, SXTW #s]` | 扩展寄存器偏移 |
| `label` | 字面量（`LDR` 专用） |

### 20.14 立即数范围速查

| 指令/形式 | 范围 |
| --- | --- |
| `ADD`/`SUB` imm12 | 0–4095（可 LSL #12） |
| `LDUR`/`STUR` imm9 | -256–255 |
| `LDR`/`STR` 无符号偏移（64 位） | 0–32760（步长 8） |
| `LDP`/`STP` imm7（64 位） | -512–504（步长 8） |
| `B`/`BL` | ±128MB |
| `B.cond`/`CBZ` | ±1MB |
| `TBZ`/`TBNZ` | ±32KB |
| `ADR` | ±1MB |
| `ADRP` | ±4GB（4KB 页） |
| `MOVZ`/`MOVK`/`MOVN` | 16 位，可移位 0/16/32/48 |

### 20.15 常用编码位

- 顶层组 `op0` = 位 `[28:25]`
- 条件码 `cond` 4 位
- `sf` = 位 31（64 位标志）
- `S` = 位 29（写标志）
- 通用寄存器字段 5 位

### 20.16 快速诊断清单

1. 汇编报 "immediate cannot be moved" → 立即数非法，改用 `MOVZ/MOVK`（§4.3、§4.4）。
2. 汇编报 "invalid addressing mode" → 偏移越界或缩放不对，改用 `LDUR`/`STUR`（§9.2）。
3. 程序返回地址丢失 → 检查 `X30` 是否被覆盖且未保存（§17.4）。
4. 多线程结果错乱 → 检查是否缺少 `LDAR`/`STLR` 或屏障（§13）。
5. 浮点比较行为异常 → 检查 NaN 分支（§11.3）。
6. 修改系统寄存器不生效 → 补 `ISB`（§13.4）。
7. 栈访问异常 → 检查 `SP` 是否 16 字节对齐（§2.3）。
8. 32/64 位混用出错 → 检查 `Wn` 写入是否清零高位（§2.1）。
9. 条件分支 "out of range" → 改用跳板或反转条件（§10.2）。
10. 大结构体返回错误 → 检查 `X8` 间接结果约定（§17.3）。

---

## 21. 参考

- ARM Architecture Reference Manual for A-profile architecture (ARM DDI 0487)：<https://developer.arm.com/documentation/ddi0487/latest/>
- ARMv8-A Instruction Set Architecture（Learn the Architecture 系列）：<https://developer.arm.com/documentation/102374/latest/>
- Procedure Call Standard for the Arm 64-bit Architecture (AAPCS64)：<https://github.com/ARM-software/abi-aa>
- Arm A64 Instruction Set Architecture（XML 机器可读规范）：<https://github.com/ARM-software/XML-Architecture-Library>
- GNU Binutils / gas 文档：<https://sourceware.org/binutils/docs/as/>
- LLVM AArch64 后端文档：<https://llvm.org/docs/>
- *Armv8-A Architecture Overview*（白皮书）
- *Computer Organization and Design: The Hardware/Software Interface, ARM Edition*（Patterson & Hennessy）
- Linux 内核 arm64 架构文档：<https://www.kernel.org/doc/html/latest/arm64/>
