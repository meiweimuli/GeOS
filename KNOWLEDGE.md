# GeOS 知识参考书（通用知识）

> 本文档是**通用知识参考书**，覆盖阅读与实现一个 ARM64 教学内核所需的原理层知识：
> ARM64 架构（寄存器/指令/异常/MMU）、ELF、设备树、裸机 C 惯用法、操作系统原理、QEMU、编译与链接、调试。
> 每个词条讲**通用机制原理**（为什么这么做、硬件背后做了什么），并标注项目 `file:line` 仅用于回查对照。
> **不写 GeOS 具体实现**——逐行实现讲解见各 `phaseN.md`，阶段计划见 `openspec/changes/`。
> **项目引用规范**：统一写 `phaseN/file[:line]`。跨多阶段演进的文件（`boot.S`、`mm.c`、`proc.c`、
> `sched.S`、`vectors.S`、`irq.c`、`elf.c` 等）以**最新实现（phase11）**为准；
> 仅当说明某特性首次引入的阶段时才用对应 phase（如 GIC 初始化 `phase2/gic.c`）。
> 建议按 `basics` → `phase0` → … 顺序读源码，同时用本文档查词条。

---

# 第 1 章 ARM64（AArch64）基础知识

## 1.1 通用寄存器与调用约定

### 1.1.1 寄存器概览
AArch64 提供 **31 个 64 位通用寄存器 `x0`~`x30`**，加若干专用寄存器：

| 寄存器 | 64 位 | 32 位 | 角色（AAPCS64，AArch64 Procedure Call Standard，AArch64 过程调用标准） | 说明 |
|---|---|---|---|---|
| 参数/返回 | `x0`~`x7` | `w0`~`w7` | 函数参数 1-8 + 返回值 | **caller-saved** |
| 临时 | `x9`~`x15` | `w9`~`w15` | 编译器临时 | caller-saved |
| IP0/IP1 | `x16`~`x17` | — | 内部过程调用/PLT（Procedure Linkage Table，过程链接表）跳板 | 被调方可不保存 |
| 平台 | `x18` | — | 平台保留（iOS/trap 用） | 通常不用 |
| **被调方保存** | `x19`~`x28` | `w19`~`w28` | 跨函数存活的值 | **callee-saved** |
| 帧指针 | `x29` | — | FP（可用作一般寄存器） | callee-saved |
| 链接寄存器 | `x30` | — | LR：`bl` 的返回地址 | callee-saved（入栈保护） |
| 栈指针 | `sp` | — | 栈指针（EL0/EL1 各自独立） | 16 字节对齐 |
| 零寄存器 | `xzr`/`wzr` | — | 恒为 0，可作源/目的 | 汇编器把 `mov x0,xzr` 当清零 |
| 程序计数器 | `pc` | — | 不可直接读写 | 只能经 `b/bl/ret/eret` 等改变 |

**关键规则：写 32 位寄存器会把高 32 位清零。**
`mov w0, #1` 等价于 `mov x0, #1`（因为 `w0` 的高 32 位归零）。
编译器经常用 `w` 寄存器做 32 位运算来省指令。

### 1.1.2 调用约定（AAPCS64）细节
为什么这决定了 `cpu_switch_to` 只保存一部分寄存器（`phase3/4/5 sched.S`）：

- **参数传递**：前 8 个参数依次进 `x0`-`x7`；第 9 个起从 `sp` 开始按序压栈。浮点参数用 `v0`-`v7`（本项目禁 FP）。
- **返回值**：`x0`（32 位返回值用 `w0`，高 32 位未定义）。
- **caller-saved（x0-x18）**：调用方在调函数**前**保存所需值，被调方可随意践踏。
- **callee-saved（x19-x28、x29、x30、sp）**：被调方若使用，必须在入口保存、出口恢复，返回时保持原值。
- 栈向下增长，**`sp` 必须 16 字节对齐**（任何时刻）；这是 `phase5/linker.ld` 里 `ALIGN(16)` 的原因。

**推论**：上下文切换（`cpu_switch_to`）发生在"两个函数之间"，此时 x0-x18 的值
调用方本就不指望跨函数存活，所以只需保存 callee-saved：x19-x28 + fp + sp + lr = 13 个 64 位。
多保存反而是浪费；少保存则被切换的线程回来时寄存器被破坏。

### 1.1.3 汇编调用 C 的参数实例（`phase5/boot.S:72-73`）
```asm
mov  x0, x20        ; 之前保存的 DTB（Device Tree Blob，设备树二进制）地址放入 x0 —— 这就是 kernel_main 的第一个参数
bl   kernel_main    ; 调用 C 函数
```
C 端 `void kernel_main(unsigned long dtb)` 拿到的 `dtb` 就是 x0 的值。

## 1.2 PSTATE 与系统寄存器

### 1.2.1 PSTATE（Processor State，处理器状态）
`PSTATE` 是逻辑上的处理器状态视图（不是物理寄存器），由 `SPSR_<EL>`
（Saved Program Status Register，保存的程序状态寄存器）保存/恢复：

| 位 | 名称 | 值含义 | 功能（不设/设错的后果） |
|---|---|---|---|
| `[31:28]` | N/Z/C/V | 条件标志 Negative/Zero/Carry/oVerflow：负数/零/进位/溢出 | `cmp`/`add` 等运算自动设置；条件分支（`b.eq`/`b.hs`）读它决定跳不跳。标志乱 → 分支全乱 |
| `[9]` | D | Debug mask | 1=屏蔽 debug 异常（软件断点/单步）。调试器用，平时 0 |
| `[8]` | A | SError mask | 1=屏蔽异步系统错误（SError，System Error，外部总线/互连错误）。常置 1 防意外吞掉 |
| `[7]` | I | IRQ mask | 1=**屏蔽普通中断**（IRQ，Interrupt Request，中断请求）。本项目开关中断就是置/清这一位（`daifset/daifclr #2`） |
| `[6]` | F | FIQ mask | 1=屏蔽快速中断（FIQ，Fast Interrupt Request，快速中断请求）。本项目不用 FIQ |
| `[4]` | M[4] | 0=AArch64，1=AArch32 | 当前指令集。AArch64 内核必须为 0 |
| `[3:2]` | M[3:2] | EL 号：00=EL0/01=EL1/10=EL2/11=EL3 | 当前运行级别。异常进高 EL、`eret` 回低 EL 都改它；`CurrentEL[3:2]` 可读 |
| `[1:0]` | M[1:0] | 00=ELt（用 SP_EL0），01=ELh（用 SP_EL1/2） | SP 选择：ELh 用本 EL 专用 `SP_ELx`，ELt 用 `SP_EL0`。异常入口用哪个栈由它决定（见 1.3.3） |

**DAIF（Debug/SError/IRQ/FIQ 屏蔽位）与中断**：D/A/I/F 四位各自对应一类异常源（debug/SError/IRQ/FIQ），
"mask 位=1"意味着**该类型异常进入时被忽略**（进入异常时硬件还会自动再屏蔽同类）。
本项目只开 IRQ，所以关中断 = `daifset #2`（I=1），开 = `daifclr #2`。

**M 字段与 `eret`（Exception Return，异常返回）**：`eret` 从 `SPSR_<EL>` 恢复整个 PSTATE（含 M），所以"返回后到哪个 EL、
用哪个 SP、开不开中断"全部由 SPSR 里的 M 字段 + DAIF 位决定（见 1.2.3 的 SPSR_EL2=0x5）。

**CurrentEL（Current Exception Level register，当前异常级别寄存器）：读取当前 EL**：`mrs x0, CurrentEL`，只读（不能 `msr` 改）。
- 编码：`EL[3:2]` = **EL 号 × 4**——`0x0`=EL0、`0x4`=EL1、`0x8`=EL2、`0xC`=EL3。
  为什么是"EL 号×4"而不是 `EL[0]` 低位：这是 ARM 硬件约定（`CurrentEL[3:2]` 的 `EL`
  字段与 `SPSR.M[3:2]` 对齐），所以比较要用 0x4/0x8 而非 1/2。
- **本质**：它就是当前 PSTATE 里 `M[3:2]` 的可读镜像——改 EL 只有两条路：
  异常进入（升 EL，自动改）和 `eret`（降 EL，从 SPSR 恢复），`CurrentEL` 只是告诉你"现在在哪"。
- 用途：boot 时判断"QEMU 是从 EL1 还是 EL2 拉起来的"（`phase5/boot.S:25-27`
  `cmp x0,#0x8; b.eq drop_to_el1`）；调试时确认运行级别。
- 判 EL 的另一种方式：`mrs x0, SPSR_EL1` 不行（SPSR 是异常快照），所以判"当前 EL"
  就用 `CurrentEL`。

**屏蔽/解屏蔽中断**（`phase5/irq.c:13-18`）：
```asm
msr daifclr, #2   ; 清 PSTATE.I（开 IRQ）  —— DAIF 作为别名寄存器
msr daifset, #2   ; 置 PSTATE.I（关 IRQ）
```
立即数编码：bit6=F、bit7=I、bit8=A、bit9=D，`#2` 只作用 I 位。

### 1.2.2 系统寄存器访问语法
- `mrs x0, <sysreg>`：读系统寄存器到通用寄存器（Read System Register）。
- `msr <sysreg>, x0`：写。
- `msr daifclr/daifset, #imm`：对 DAIF 的特例（立即数操作数）。
- `msr SPSR_EL2, x1` 等：EL 后缀决定"从当前 EL 角度操作哪个副本"。

### 1.2.3 系统寄存器字段功能详解
讲解方式：**字段 → 值含义 → 功能/不设的后果**，让每个配置都能理解"为什么这么写"。

**① 启动/降级相关（EL2 → EL1，`phase5/boot.S`）**

`HCR_EL2`（Hypervisor Configuration Register，Hypervisor 配置寄存器）
| 字段 | 本项目值 | 功能 |
|---|---|---|
| bit31 `RW` | `1` | 决定 EL1 用 AArch64(1) 还是 AArch32(0)。**不设 → 降权后 EL1 变 32 位，64 位内核直接崩** |
| 其余位 | `0` | 虚拟化相关（VM/TGE/TDZ…），单机不用 |

`CNTHCTL_EL2`（Counter-timer Hypervisor Control register，Hypervisor 定时器控制寄存器：放行 EL1 访问虚拟定时器/计数器）
| 字段 | 本项目值 | 功能 |
|---|---|---|
| bit3 `EL1VCTEN` | `1` | 放行 EL1 **读** `CNTVCT_EL0`（Counter-timer Virtual Count register，虚拟计数寄存器）；0=读到 trap 到 EL2 |
| bit4 `EL1VCEN` | `1` | 放行 EL1 访问 `CNTV_CTL_EL0`（虚拟定时器控制）/`CNTV_TVAL_EL0`（虚拟定时器值）；0=trap |
| 合计 | `0x18` | 为什么：虚拟化下 timer 归 hypervisor 管、默认全 trap；QEMU 单机不用虚拟化 → 全放行。**不设 → EL1 里 `mrs/msr cntv_*` 全部异常，定时器不工作（Phase 2 经典坑）** |

`CNTVOFF_EL2`（Counter-timer Virtual offset register，虚拟偏移寄存器）：虚拟计数偏移。
`CNTVCT_EL0 = CNTPCT_EL0`（Physical Count register，物理计数寄存器）`- CNTVOFF`。
功能：让 guest 看到"被冻结/偏移"的时间（虚拟化语义）。单机设 `0` 即可。

`ELR_EL2`（Exception Link Register，异常链接寄存器）：`eret` 时写入 PC 的目标地址（降权后继续执行的位置）。
`SPSR_EL2`：`eret` 时写入 PSTATE 的目标状态。本项目值 `0x5` = `M[3:0]=0101`：
AArch64 + EL1 + **SP_EL1（EL1h）** + DAIF 全开。
功能：`eret` 是"原子恢复"——同时把 ELR→PC、SPSR→PSTATE，一次完成降级。

**② 内存/MMU 相关（`phase5/mm.c`）**

`MAIR_EL1`（Memory Attribute Indirection Register，内存属性间接寄存器）：8 个 8 位内存属性槽，见 1.4.3 详解。
`TCR_EL1`（Translation Control Register，翻译控制寄存器）：翻译配置，见 1.4.4 详解。

`TTBR0_EL1` / `TTBR1_EL1`（Translation Table Base Register）
| 字段 | 含义 | 功能 |
|---|---|---|
| `BADDR[47:12]` | 页表基址（4KB 对齐，低 12 位为 0） | 该地址空间第一级页表的物理地址 |
| `[63:48]` | ASID（可选，宽度由 TCR.AS 决定） | 地址空间标识，TLB（Translation Lookaside Buffer，翻译旁路缓存）用它区分进程，可避免切换进程时全刷 TLB |
| bit1 `CnP` | common not private | 多核共享同一张页表时置 1，可省 TLB 刷（本项目不用） |
功能：TTBR0 管低半地址（`T0SZ` 对应的 VA 范围）、TTBR1 管高半；地址高位符号是 0 还是 1
决定走哪张表。**进程切换 = 换 TTBR0 + 刷 TLB**（本项目没配 ASID，所以每次 `tlbi` 全刷）。

`SCTLR_EL1`（System Control Register，系统控制寄存器——总开关）
| 字段 | 本项目值 | 功能 |
|---|---|---|
| bit0 `M` | `1` | **MMU 使能**。0=物理寻址（无翻译）；1=所有访存/取指都按页表翻译。**开 M 的瞬间起，下一个地址就必须能翻译，否则立刻 Data/Instr Abort**——所以它是"9 步顺序"的最后一步 |
| bit2 `C` | `1` | 数据/统一缓存使能。0=缓存全 bypass（每次访存到内存，慢）；1=按 MAIR 的 Normal/Device 决定是否缓存 |
| bit12 `I` | `1` | 指令缓存使能 |
| bit1 `A` | `0` | 对齐检查。1=非对齐访问触发对齐异常；0=容忍（本项目不开，简化） |
| 改法 | — | 写 `SCTLR` 后必须 `isb` 让改动立即生效 |

`CPACR_EL1`（Coprocessor Access Control Register，协处理器访问控制寄存器——FPU（Floating-Point Unit，浮点单元）的开关）
| 字段 | 本项目值 | 功能 |
|---|---|---|
| bit21:20 `FPEN` | `11` | 放行 EL0/EL1 访问浮点/NEON（ARM 的 Advanced SIMD 指令集扩展）。`00/01`=全部 trap；`10`=EL0 trap、EL1 放行；`11`=全放行。**不设 → 任何浮点指令触发 Undefined 异常（EC=0x00）**，编译器自动生成的 NEON 代码也会炸 |
| 其余位 | `0` | `ZEN`(SVE)/`TTA`(trace trap) 等，本项目不用 |
为什么内核要 `-mgeneral-regs-only`：保证内核代码永不碰 FP 寄存器，则"切走时的 FP 现场 = 纯用户状态"，切进程时才能安全保存/恢复（见 5.8.4）。

`VBAR_EL1`（Vector Base Address Register，异常向量基址寄存器）：2KB 对齐的异常向量表基址。**不装 → 异常跳到 0（直接崩）**。

**③ 异常现场相关（`phase5/vectors.S`、`phase5/kernel.c`）**
`ELR_EL1`：异常发生时被中断指令的 PC（硬件自动写）。RESTORE 写回后 `eret` 恢复执行点。
`SPSR_EL1`：异常发生时 PSTATE 的快照（硬件自动写）。RESTORE 写回后 `eret` 恢复状态。
`ESR_EL1`（Exception Syndrome Register，异常综合寄存器）
| 字段 | 含义 | 功能 |
|---|---|---|
| `[31:26]` EC | 异常类 | 告诉软件"发生了什么"（SVC？Data Abort？未定义指令？）。**异常分发靠它**（见 1.3.4） |
| `[25]` IL | 指令长度 | 1=AArch64 指令（恒 4 字节）；AArch32 下 0/1 区分 2/4 字节指令 |
| `[24:0]` ISS | 原因子字段 | 随 EC 而异：Data Abort 含 DFSC（fault 等级）、读/写标志、FAR 有效性等。P10 缺页处理看它区分"读/写、是否缺页" |
`FAR_EL1`（Fault Address Register，故障地址寄存器）：故障虚拟地址（abort 类异常由硬件写）。调试打印、P10 缺页服务都靠它。
`SP_EL0`/`SP_EL1`：两级栈指针。异常入口切到目标 EL 的 `SP_ELx`（见 1.3.3）；用户进程的栈指针存在 `SP_EL0`（`SAVE_EL0` 里 `mrs sp_el0` 读取保存）。

**④ 定时器相关（`phase2/timer.c`）**
| 寄存器 | 字段 | 功能 |
|---|---|---|
| `CNTFRQ_EL0`（Counter-timer Frequency register，计数器频率寄存器） | 全 64 位 | 计数器频率（QEMU virt 62.5MHz）。把 tick 数换算成秒/毫秒 |
| `CNTV_TVAL_EL0`（Counter-timer Virtual Timer value register，虚拟定时器值寄存器） | 全 64 位 | 倒数比较器：写初值后每计数周期减 1，**到 0 触发定时器中断** |
| `CNTV_CTL_EL0`（Counter-timer Virtual Timer Control register，虚拟定时器控制寄存器） | bit0 `ENABLE` | 1=使能倒数（开始计时）；0=停表 |
| | bit1 `IMASK` | 1=屏蔽到期中断（只置 ISTATUS 不发 IRQ） |
| | bit2 `ISTATUS` | 只读，1=已到期（TVAL 已到 0） |
工作流：写 `TVAL` → 置 `ENABLE` → 每 tick 减 1 → 到 0 → `ISTATUS=1` 且发 IRQ。
**处理 IRQ 时必须 reload `TVAL`**，否则定时器不再触发（"Tick 跳秒"的排查点）。

## 1.3 异常与向量表

### 1.3.1 异常级别（Exception Level，EL）与为什么要分级
| EL | 名称 | 运行内容 |
|---|---|---|
| EL0 | 用户态 | 普通程序（本项目 user_exec / init_user） |
| EL1 | 内核态 | 操作系统（本项目内核） |
| EL2 | 虚拟化 | Hypervisor（QEMU 可从此启动） |
| EL3 | 安全监控 | Secure Monitor |

**分级的意义**：低 EL 不能访问高 EL 的敏感资源（系统寄存器、物理内存全权、特殊指令）。
用户程序想干特权事，只能通过"异常"进入内核（EL1），由内核代理执行——这就是系统调用的安全模型。

**EL 转换的两种方向**：
- **进更高 EL（异常 entry）**：硬件自动保存现场、切栈、设异常向量。
- **回更低 EL（异常 exit）**：`eret` 指令，用保存的 ELR/SPSR 恢复。

### 1.3.2 异常 entry 时硬件自动做了什么（理解向量代码的前提）
当发生同步异常/IRQ 时，硬件**原子地**完成：
1. 把返回地址存入 `ELR_<当前EL>`（同步异常=出问题的那条指令，IRQ=中断点）；
2. 把 `PSTATE` 完整快照存入 `SPSR_<当前EL>`；
3. 把异常级别/栈按 `SPSR.M` 切换（进入更高 EL，DAIF 按规则屏蔽）；
4. 把 `PC` 设为 `VBAR_EL1 + 偏移`（对应 16 槽之一）。

**注意**：硬件只保存了 ELR 和 SPSR。**通用寄存器是软件（SAVE 宏）保存的**——
这就是 `phase5/vectors.S` 里 `SAVE_EL1/SAVE_EL0` 存在的原因。若漏存任何寄存器，
C 处理函数一执行就会破坏被中断程序的现场。

### 1.3.3 向量表：16 个槽位
`VBAR_EL1` 指向 **2KB 对齐**的表，16 槽 × 128 字节：

| 偏移 | 异常来源 | 典型事件 | 本项目 |
|---|---|---|---|
| `0x000` | 当前 EL 同步 + SP_EL0（EL1t） | 内核态用 SP_EL0 时 | 不用 |
| `0x080` | 当前 EL IRQ + SP_EL0（EL1t） | | 不用 |
| `0x100` | 当前 EL FIQ + SP_EL0 | | 不用 |
| `0x180` | 当前 EL SError + SP_EL0 | | 不用 |
| `0x200` | 当前 EL 同步 + SP_EL1（EL1h） | SVC、abort（内核态） | `common_sync_el1` |
| `0x280` | 当前 EL IRQ + SP_EL1 | 定时器（内核态被打断） | `common_irq_el1` |
| `0x300` | 当前 EL FIQ + SP_EL1 | 快中断 | 不用 |
| `0x380` | 当前 EL SError + SP_EL1 | 异步错误 | 不用 |
| `0x400` | Lower EL AArch64 同步 | **`svc #0`（Supervisor Call，监管调用）系统调用（EL0→EL1）** | `common_sync_el0` → `handle_syscall` |
| `0x480` | Lower EL AArch64 IRQ | 用户程序被打断 | `common_irq_el0` |
| `0x500` | Lower EL AArch64 FIQ | | 不用 |
| `0x580` | Lower EL AArch64 SError | | 不用 |
| `0x600`-`0x780` | Lower EL AArch32 四种 | 32 位兼容 | 不用 |

**SP 选择规则**：异常进入哪个 EL 由目标 `SPSR.M[3:2]` 决定（从 EL0 进 EL1 → M=01）；
**用哪个 SP 由目标 `M[0]` 决定**——`M[0]=1`（ELh）用 `SP_EL1`，`M[0]=0`（ELt）用 `SP_EL0`，
与"被打断方"无关。本项目从 EL0 陷入后目标为 EL1h（`SPSR.M=0b0101`），
故 0x400/0x480 槽异常进内核后一律用 `SP_EL1` 栈（`phase5/vectors.S:113-129`）。

**为什么每槽 128 字节**：足够放几条 `b` 跳转（8 字节）。真正大段的 SAVE/RESTORE
放在表外 stub，表内只 `b common_*`（`phase5/vectors.S:114-129`）。

**为什么表要 2KB 对齐**：硬件把 `VBAR_EL1` 的低 11 位当 0 用；不 2KB 对齐直接挂。

### 1.3.4 ESR 的 EC 字段（`ESR_EL1[31:26]`）
| EC | 含义 | 本项目 |
|---|---|---|
| `0x00` | Unknown（未定义指令/FP 未使能） | phase1 陷阱（NEON 向量化） |
| `0x15` | SVC（AArch64） | `handle_syscall` 分发 |
| `0x20`/`0x21` | Instruction Abort（EL0/EL1） | 打印死循环 |
| `0x24`/`0x25` | Data Abort（EL0/EL1） | 打印 FAR 死循环 |
| `0x30`-`0x35` | Breakpoint/Watchpoint/Step | 调试用 |
| `0x3C` | BRK（软件断点） | 调试用 |

### 1.3.5 现场保存：pt_regs 与保存布局
异常处理要安全调用 C 再返回，必须保存全部现场（31 个通用寄存器 + sp + pc + pstate），
返回时完全恢复再 `eret`。通用约定：
- 定义一个与汇编偏移**严格对应**的结构（如 `pt_regs`，本项目回查 `phase5/pt_regs.h`）；
- `SAVE` 宏按偏移逐条 `stp` 入栈，`RESTORE` 对称恢复；
- **偏移必须与汇编完全一致**——C 代码 `regs->x[8]` 就是栈上对应位置。

`sp` 字段的取法因来源而异（`phase5/vectors.S`）：
- 内核态陷入：当前 `sp` 就是被打断时的内核栈指针，`add` 回算原值；
- 用户态陷入：用户栈指针在 `sp_el0`（EL0 用独立栈），`mrs sp_el0` 读取；
  `RESTORE` 里要 `msr sp_el0` 写回，否则用户程序栈指针丢失。
（逐条指令讲解见对应 `phaseN.md`。）

## 1.4 内存管理单元（Memory Management Unit，MMU）与 4 级页表

### 1.4.1 虚拟地址布局与翻译级别
AArch64 默认 48 位虚拟地址（本项目 `TCR.T0SZ=16` → 64-16=48 位）。

```
63            48  47            39  38            30  29            21  20            12  11     0
+---------------++---------------+---------------+---------------+----------------+----------+
| 符号扩展 (T1SZ/T0SZ) |   L0 索引     |   L1 索引     |   L2 索引     |    L3 索引      |  页内偏移  |
|   （高半 T1SZ 用 TTBR1，低半 T0SZ 用 TTBR0）   |   9 位        |   9 位        |    9 位         |  12 位     |
```

| 级别 | vaddr 位 | 索引宽 | 每项覆盖 | 512 项覆盖 | 本项目 |
|---|---|---|---|---|---|
| L0 | [47:39] | 9 | 512GB | 256TB | `pg_l0`，只用 [0] |
| L1 | [38:30] | 9 | 1GB | 512GB | 设备/内存分界 |
| L2 | [29:21] | 9 | 2MB | 1GB | 内核 2MB 块 / 指向 L3 |
| L3 | [20:12] | 9 | 4KB | 2MB | 用户 4KB 页 |

**索引计算**：`idx_L2 = (va >> 21) & 0x1FF`、`idx_L3 = (va >> 12) & 0x1FF`
（`map_page`，`phase5/mm.c:169-171`）。

### 1.4.2 描述符：先看低 2 位，再看在第几级

页表里每一项叫**描述符（Descriptor）**。类型由**最低 2 位**决定，但 `11` 的含义随所在级别而变：

| 低 2 位 | 含义 | 出现在哪 |
|---|---|---|
| `00` | 无效（未映射） | 任意级别 |
| `01` | **块描述符（Block）**：直接映射一大块（L1=1GB、L2=2MB），不再下钻 | 仅 L1/L2 |
| `11` | 指向下一级：**L0/L1/L2 是表描述符**（指向下一级表）；**L3 是页描述符**（指向 4KB 页帧） | L0~L3 |

> 记忆点：**`11` 在 L0-L2 叫"表"，在 L3 叫"页"**——靠级别区分，不靠位本身。
> 用户 4KB 页必须走 L3 的 `11`；内核 2MB 大块走 L2 的 `01`。

三类描述符的位域：

**① 表描述符（Table，L0/L1/L2 指向下一级表）**
```
[1:0]  = 11（类型）
[47:12]= 下一级表的物理基址（4KB 对齐，低 12 位为 0）
其余位  = 访问控制（NSTable/APTable/UXNTable/PXNTable），教学内核不用，置 0
```

**② 块描述符（Block，L1=1GB / L2=2MB 大块）**

| 位 | 名称 | 含义 |
|---|---|---|
| [0] | Valid | 1=有效 |
| [1] | 块标志 | =0（配合 [0]=1，即低 2 位=01） |
| [2:4] | AttrIndx（Attribute Index，属性索引） | MAIR 属性索引：0=Normal、1=Device（本项目） |
| [5] | NS（Non-Secure，非安全） | 0=安全，1=非安全 |
| [6:7] | AP（Access Permission，访问权限） | 权限：00=仅 EL1 读写；01=EL1+EL0 读写；10=仅 EL1 只读；11=EL1+EL0 只读 |
| [8:9] | SH（Shareability，共享性） | 共享：00=非共享；01=保留；10=Outer；11=Inner |
| [10] | AF（Access Flag，访问位） | **必须置 1**，否则首次访问触发 fault |
| [11] | nG（not Global，非全局） | 配合 TTBR0 的 ASID 区分进程 |
| [53] | PXN（Privileged Execute Never） | 1=禁止 EL1 取指 |
| [54] | UXN（Unprivileged Execute Never） | 1=禁止 EL0 取指 |
| [47:21] | 物理地址 | 2MB 块基址（低 21 位为 0；L1 的 1GB 块为 [47:30]） |

**③ 页描述符（Page，L3，4KB 页）** —— 与块描述符**完全同构**，只差两点：
- [1:0] = `11`（不是 `01`）；
- 物理地址字段是 `[47:12]`（4KB 页基址，低 12 位为 0）。

所以组装代码只差最后一个常量：表 `0x3`、块 `0x1`、页 `0x3`。

**项目中的具体值**（`phase5/mm.c:52-59`）：
```c
#define DESC_TABLE 0x3UL        /* 低 2 位 11：L0-L2 表 / L3 页 */
#define DESC_BLOCK 0x1UL        /* 低 2 位 01：块 */
#define ATTR_AF       (1UL<<10) /* bit10 访问位 */
#define ATTR_SH_INNER (3UL<<8)  /* bit8-9 SH=11：Inner Shareable */
#define ATTR_AP_RW_EL1 (0UL<<6) /* AP=00：仅 EL1 读写 */
#define ATTR_AP_RW_EL0 (1UL<<6) /* AP=01：EL1+EL0 读写（用户页） */
#define ATTR_IDX_NORMAL 0UL     /* AttrIndx=0 → MAIR Attr0(Normal) */
#define ATTR_IDX_DEVICE 1UL     /* AttrIndx=1 → MAIR Attr1(Device) */
```
组装示例：
- 表：`next_table | DESC_TABLE`（如 `pg_l0[0] = pg_l1 | 0x3`，`phase5/mm.c:72`）
- 内核 2MB 块：`paddr | AF | SH | AP_EL1 | (ATTR_IDX_NORMAL<<2) | DESC_BLOCK`（`phase5/mm.c:89-90`）
- 用户 4KB 页：`paddr | AF | SH | AP_EL0 | (ATTR_IDX_NORMAL<<2) | 0x3`（`phase5/mm.c:186`）

> 提示：`(ATTR_IDX_NORMAL<<2)` 就是把 AttrIndx 拼进 [2:4] 的移位写法；
> `(0<<2)` 数值为 0，容易误读成"没设置"，实际是 AttrIndx=0（Normal）。

### 1.4.3 MAIR：内存属性详解
`MAIR_EL1` = 8 个 **8 位属性槽**（Attr0 在最低位字节，Attr7 最高）。页表描述符的
`AttrIndx[2:4]`（3 位，0-7）选一个槽——**描述符只记索引，真正的语义存在 MAIR**。
这样内核可以预设几种属性（Normal/Device/缓存策略…），页表里只放 3 位引用，省位。

**① Device 内存**（低 4 位编码；MMIO（内存映射 I/O，见 4.1）专用）
| 编码（8 位值） | 名称 | 语义 |
|---|---|---|
| `0x00` | Device-nGnRnE | 全不优化（最保守） |
| `0x04` | Device-nGnRE | 允许提前写确认（E），禁合并（G）、禁重排（R） |
| `0x08` | Device-nGRE | 允许合并 |
| `0x0C` | Device-GRE | 全允许 |

三个字母含义（每个都是"硬件可对你做的优化"，前缀 n = 禁止）：
- **G / gathering（合并）**：连续多次小读写能否合并成一次总线事务。串口这种**有副作用**
  的寄存器绝不能合并（一次写 = 一个字符），否则两次 `write` 可能变一次。
- **R / reordering（重排）**：CPU/总线能否打乱访问顺序。设备寄存器**次序即语义**
  （先写使能再写数据），乱序会破坏时序。
- **E / early write acknowledge（提前写确认）**：写完后不等设备真正收下就继续。
  `UART`（Universal Asynchronous Receiver/Transmitter，通用异步收发器）这类"写 FIFO"设备可接受（FIFO 已缓存数据），故可用 `nGnRE`。

**② Normal 内存**（低 4 位 `10xx` = Write-Back；缓存策略在 bit[5:4]）
| 编码 | 名称 | 语义 |
|---|---|---|
| `0xFF` | Normal WBWA | Write-Back（写回）、Read-Allocate + Write-Allocate：读写都缓存，回写时机由缓存决定——**RAM 用这个，性能最好** |
| 其他 | Write-Through / Non-cacheable | 写直达内存 / 不缓存（教学内核不常用） |

为什么 Device 不能缓存而 Normal 能：缓存是"留副本，之后可能覆盖/延迟"，
而设备寄存器每次访问都有副作用（读可能消费数据、写有动作），副本会破坏语义；
RAM 只是数据，副本安全。**这就是串口/GIC（Device 不可缓存）与 RAM（Normal 可缓存）的分野**。

**本项目 `MAIR=0x04FF`**：Attr0=0xFF（Normal WBWA，给 RAM）、Attr1=0x04（Device-nGnRE，给 MMIO）。
页表描述符 `AttrIndx=0` → RAM、`AttrIndx=1` → 设备（见 1.4.2 项目宏 `ATTR_IDX_*`）。

### 1.4.4 TCR 位域与功能（`phase5/mm.c:98-103`）
TCR 是"地址翻译的全局配置"，每个字段回答一个问题：
- **虚拟地址多大？**（T0SZ/T1SZ）→ 分几级翻译、每次走几张页表
- **页多大？**（TG0/TG1）→ 描述符覆盖范围、L3 页大小
- **缓存/共享怎么定？**（IRGN/ORGN/SH）→ 与多核一致性、性能相关
- **物理地址多大？**（IPS）→ 描述符里能编码多少物理地址位

| 字段 | 本项目值 | 功能（答错的后果） |
|---|---|---|
| [5:0] T0SZ | 16 | 低半地址空间宽度 = 64-T0SZ = **48 位**。决定 VA 分几级翻译（48 位 → 4 级 L0-L3）与索引位数 |
| [7] EPD0 | 0 | 不禁用 TTBR0 遍历。1=低半任何访问直接故障（不查表） |
| [9:8] IRGN0、[11:10] ORGN0 | 1/1 | 低半的 Inner/Outer 缓存策略（Write-Back）。与缓存一致性协议相关，QEMU 教学单核影响小 |
| [13:12] SH0 | 3（Inner） | 共享性：该内存是否多核共享、用什么一致性语义。教学选 Inner Shareable |
| [15:14] TG0 | 0（4KB） | 低半页粒度：00=4KB、01=64KB、10=16KB。**决定 L3 页大小与 BADDR 对齐要求** |
| [21:16] T1SZ | 16 | 高半地址空间宽度 = 48 位（可与 T0SZ 不同） |
| [22] A1 | 0 | ASID 从 TTBR0 取(0)还是 TTBR1(1)。本项目未用 ASID（切换靠全刷 TLB） |
| [23] EPD1 | 0 | 不禁用 TTBR1 遍历 |
| [25:24] IRGN1、[27:26] ORGN1 | 1/1 | 高半缓存策略 |
| [29:28] SH1 | 3 | 高半共享性 |
| [31:30] TG1 | 2（4KB） | 高半页粒度。**TTBR1 的 4KB 编码是 `10`（TTBR0 是 `00`）**——最常见写错点，错则页表解析全乱 |
| [34:32] IPS | 2（40 位） | 物理地址宽度（PA 上限 1TB）。**决定描述符能编码的物理地址位数**；比实际 PA 小 → 高位物理地址访问出错 |
| [36] AS | 0 | ASID 宽度：0=8 位、1=16 位 |
| [37] TBI0 | 0 | top-byte ignore：1=忽略 VA 最高字节（Linux 用于 tagged pointer）。本项目 0 |

本项目 tcr 变量拼接：`(16<<0)|(16<<16)|(0<<14)|(2<<30)|(3<<12)|(3<<28)|(1<<8)|(1<<24)|(1<<10)|(1<<26)|(2<<32)`。
其中 `3<<12`=SH0、`3<<28`=SH1、`1<<8`/`1<<24`=IRGN、`1<<10`/`1<<26`=ORGN、`2<<32`=IPS、
`0<<14`=TG0（4KB）、`2<<30`=TG1（4KB）；T0SZ/T1SZ 由 `16<<0`/`16<<16` 显式给出，其余位默认 0。

### 1.4.5 打开 MMU 的 9 步（`phase5/mm.c mmu_init`）
1. 清零页表；
2. 连表链 `L0[0]→L1`、`L1[0]→L2_dev`、`L1[1]→L2_ram`；
3. 映射设备区（UART 0x09000000、GIC 0x08000000 的 2MB 块，Device）；
4. 映射内核 RAM（0x40000000 起 64×2MB，Normal）；
5. `MAIR`；
6. `TCR`；
7. `TTBR0/TTBR1` = pg_l0，`isb`；
8. `tlbi vmalle1; dsb sy; isb`（清 TLB + 屏障）；
9. `SCTLR.M=1,C=1,I=1` 开 MMU/缓存。

**为什么顺序重要**：先配好页表/属性再开 MMU，避免"开了 MMU 却没有有效翻译"的瞬间
（MMU 一开，下一条取指/访存就按虚拟地址翻译，未映射直接 Data/Instr Abort）。

### 1.4.6 identity mapping 与地址空间划分
- **identity 映射**：虚拟地址 == 物理地址。内核未做分页重定位前最省事，本项目就是。
- **TTBR0（低半）+ TTBR1（高半）**：Linux 把用户空间放 TTBR0（每进程切换）、内核放 TTBR1（恒定）。
  本项目 phase1-4 双表同指 pg_l0（单地址空间，`phase5/mm.c:106-109` 注释已说明）；phase5 用 TTBR0 做进程切换。
- **`tlbi vmalle1`**：VA 翻译缓存（TLB）在页表改后可能残留旧映射，必须全刷。
  `dsb sy` 等屏障保证刷新完成（`isb` 让后续取指用新映射）。

## 1.5 指令集速查（含寻址模式与语义）

### 1.5.1 寻址模式
| 模式 | 形式 | 语义 | 项目 |
|---|---|---|---|
| 立即数 | `mov x1,#0x18` | 立即数（AArch64 立即数有编码范围，汇编器可展开 movz/movk/movn） | `phase5/boot.S:38` |
| 寄存器 | `mov x20,x0` | 直接传（`phase5/boot.S:10` 保存 DTB 到 x20） | `phase5/boot.S:10` |
| PC 相对 | `adr x1,msg` | PC 加减 ±1MB；`adrp` ±4GB（页粒度） | `phase5/user_exec.S:9` |
| 基址+偏移 | `ldr x0,[sp,#16]` | 无符号立即数偏移（4KB 内，按访问宽度缩放） | `phase5/vectors.S` 全篇 |
| 前索引 | `stp x29,x30,[sp,#-16]!` | 先减/加偏移，再访问（! 表示更新基址） | 编译器 prologue |
| 后索引 | `str x2,[x0],#8` | 先访问，再基址+=偏移 | `phase5/boot.S:57` |

### 1.5.2 数据传送
- `ldr/stp`、`ldp/stp`：加载/成对加载。`stp` 一次写 16 字节，**要求地址 16 字节对齐**
  （`SAVE_EL1` 里 `[sp,#0],[sp,#16]…` 都是 16 对齐的）。
- `ldr x0,=sym`：伪指令，汇编器在 literal pool（常量池）存 64 位地址，
  实际变成 `ldr x0,pool; ... pool: .quad sym`。加载位置与代码基址相关。
- `adr`/`adrp`：真·PC 相对，**位置无关**（PIC，Position Independent Code，位置无关代码）——`phase5/user_exec.S` 的 `adr x1,msg`
  使程序被复制到任意地址都能找到 msg。

### 1.5.3 算术/逻辑/移位
- `add/sub/cmp`；带 s 后缀的 `adds/subs` 更新 N/Z/C/V 条件标志。
- `and/orr/eor/bic`；`tst`=and 且更新标志。
- `lsl`(<<)/`lsr`(>>)/`asr`(算术右移，符号扩展)/`ror`。
- 位域提取 `ubfx`、插入 `bfi`（编译页表操作常生成）。

### 1.5.4 分支与条件码
| 形式 | 说明 |
|---|---|
| `b label` | 无条件跳转（±128MB） |
| `bl label` | 跳转并写返回地址到 x30 |
| `blr xN` | 间接调用（函数指针） |
| `ret` | `PC = x30` |
| `cbz/cbnz xN,label` | 比较为 0/非 0 跳转 |
| `tbz/tbnz` | 测试某位跳转 |
| `b.cond` | 按条件标志跳 |

条件码表：`EQ/NE`(相等)、`CS/CC`(进位)、`MI/PL`(负/正)、`VS/VC`(溢出)、
`HI/LS`(无符号高于/不高于)、`GE/LT`、`GT/LE`（有符号比较）。
`phase5/boot.S` 的 `b.eq`/`b.hs`（hs=无符号高于等于）就是例子。

### 1.5.5 屏障与同步指令
| 指令 | 全名 | 语义 | 必须场景 |
|---|---|---|---|
| `isb` | Instruction Synchronization Barrier | 等待流水线排空，之后的取指才用新的系统寄存器值 | 改 VBAR/TCR/TTBR/SCTLR 后 |
| `dsb sy` | Data Synchronization Barrier | 等所有内存访问（读+写）完成 | TLB/页表切换后、开 MMU 前 |
| `dmb sy` | Data Memory Barrier | 保证访存顺序（不完全等完成） | 共享内存同步 |
| `tlbi vmalle1` | TLB Invalidate | 使所有 VA→PA 翻译缓存失效 | 页表修改后 |
| `wfe`/`wfi` | Wait For Event/Interrupt | 低功耗等待 | 非 0 核 parking、内核 idle |

**为什么需要屏障**：CPU 乱序执行 + 缓存层级使"读/写"可能不以程序顺序生效。
系统寄存器（VBAR、TTBR、SCTLR）的改变必须 `isb` 确保后续指令真的用了新配置；
页表/TLB 改动必须 `dsb`+`tlbi` 保证旧翻译不残留。项目里"改页表后 `tlbi vmalle1; dsb sy; isb`"
是标准三连（`phase5/mm.c:112`、`phase5/proc.c:256-260`）。

### 1.5.6 汇编器常用伪指令
| 伪指令 | 作用 | 项目 |
|---|---|---|
| `.section .text.boot` | 放入指定段 | `phase5/boot.S:5`（保证排最前） |
| `.global _start` | 导出符号 | `phase5/boot.S:6` |
| `.balign N` | 对齐到 N 字节（填充 0） | `phase5/vectors.S` 每槽 0x80/0x800 |
| `.macro NAME` / `.endm` | 宏定义 | `SAVE_EL1` 等 |
| `.equ` | 定义常量 | — |
| `.byte/.word/.quad/.ascii` | 数据定义 | `phase5/user_exec.S:17 .ascii` |
| `/* */`、`//` | 注释 | 本项目统一 `/* */` |

## 1.6 汇编/S 文件与宏（读 phase5/vectors.S 必备）
`SAVE_EL1` 是 `.macro`，展开后是一大段 `stp`。宏的好处：4 个向量公共路径可复用，
且 `.macro` 支持参数（本项目宏无参，靠名字区分 EL0/EL1 版本）。
宏内的本地标签用 `\@` 或数字标签避免多次展开冲突（本项目宏内无标签，安全）。

`ldp x0,x1,[sp,#0]` 等 16 字节对齐的要求，决定了 SAVE 里每对寄存器占 16 字节
（`sp,#0/#16/#32/…/#240`），x30 单独 `str` 到 `#240`（它前后都不成对）。

# 第 2 章 ELF（Executable and Linkable Format，可执行与可链接格式）与可执行文件

## 2.1 ELF 是什么
ELF（Executable and Linkable Format）是 Linux 与裸机程序的标准可执行格式。
它同时描述"**链接时**如何拼"（节 Section）与"**运行时**如何装"（段 Segment）：
- **节（Section）**：`.text`/`.data`/`.bss`/`.rodata`，编译器产物，链接器用。
- **段（Segment / Program Header）**：装载时的内存布局描述，加载器用。

内核产物 `kernel.elf` 完整包含两者；`objcopy -O binary` 后只剩纯字节（`kernel.bin`），
头部信息全丢——这就是"扁平二进制"。

## 2.2 ELF 文件总体布局
```
ELF 文件
├─ ELF Header（固定偏移 0，64 位版 64 字节）→ 指向下面两块
├─ Program Header Table（装载段描述）      e_phoff / e_phentsize / e_phnum
├─ 各节内容：.text .rodata .data .bss（无内容）...  （按节表排列）
└─ Section Header Table（节描述）          e_shoff / e_shentsize / e_shnum
```

## 2.3 ELF Header（`phase5/elf.c:7-22`，64 位版）
`struct elfhdr` 的字段顺序就是文件字节顺序（`packed` 防填充）：

| 偏移 | 字段 | 含义 |
|---|---|---|
| 0 | `e_ident[0..3]` | 魔数 `0x7f 'E' 'L' 'F'` |
| 4 | `e_ident[4]` | 类别：1=ELF32，2=ELF64 |
| 5 | `e_ident[5]` | 端序：1=LSB（小端），2=MSB（大端） |
| 6 | `e_ident[6]` | 版本 |
| 7-15 | `e_ident[7..15]` | ABI/填充 |
| 16 | `e_type` | 1=REL（可重定位 .o），2=EXEC（可执行），3=DYN（共享库/PIE，Position Independent Executable，位置无关可执行文件） |
| 18 | `e_machine` | 62=x86-64，183=AArch64 |
| 20 | `e_version` | 版本号 |
| 24 | `e_entry` | **入口虚拟地址**（加载后从此开始执行） |
| 32 | `e_phoff` | Program Header 表在文件中的偏移 |
| 40 | `e_shoff` | Section Header 表的偏移 |
| 48 | `e_flags` | 架构相关标志 |
| 52 | `e_ehsize` | ELF 头大小（64 字节） |
| 54 | `e_phentsize` | 每个 Program Header 大小（64 字节） |
| 56 | `e_phnum` | Program Header 个数 |
| 58 | `e_shentsize` | 每个 Section Header 大小 |
| 60 | `e_shnum` | Section 个数 |
| 62 | `e_shstrndx` | 节名字符串表索引 |

`elf_load` 只用了 `e_entry`、`e_phoff`、`e_phnum`、`e_ident` 魔数——最小加载器。

## 2.4 Program Header（`phase5/elf.c:24-33`）
64 位版每个 56 字节。加载器关心的：

| 字段 | 含义 |
|---|---|
| `p_type` | **1=PT_LOAD**（要映射进内存的段），其他（DYNAMIC/INTERP/TLS（Thread Local Storage，线程局部存储）…）本项目忽略 |
| `p_flags` | 可读(R=4)/可写(W=2)/可执行(X=1) |
| `p_offset` | 段内容在文件中的偏移 |
| `p_vaddr` | 虚拟加载地址 |
| `p_paddr` | 物理加载地址（通常与 vaddr 同） |
| `p_filesz` | 文件占用字节数（要拷贝的内容量） |
| `p_memsz` | 内存占用字节数（≥ filesz，多余部分清零= .bss） |
| `p_align` | 对齐（vaddr/p_offset 都应按此对齐） |

**为什么 memsz ≥ filesz**：`.bss` 未初始化变量不占文件空间但占内存。
装载器把 `filesz` 字节拷进页后，`filesz→memsz` 之间必须清零（本项目 `alloc_page` 已清零，见 `phase5/elf.c:58-70`）。

## 2.5 Section 与 Segment 的关系
- 一个 PT_LOAD 段通常包含多个节（如 `.text+.rodata` 合成可读可执行段，`.data+.bss` 合成可写段）。
- `.bss` 节在文件里**没有内容**（`sh_offset` 指向 0），但 `memsz` 计它。

## 2.6 加载用户程序：扁平二进制与完整 ELF

### 2.6.1 扁平二进制（位置无关代码 + 去除文件头）
1. 用位置无关代码（只用 `adr`/寄存器、无绝对地址）写程序；
2. `objcopy -O binary` 去掉 ELF 头 → 纯字节；
3. 加载器把纯字节拷到目标地址，设置入口即可运行。

**为什么能原样运行**：代码全 PC 相对（`adr`），复制到任意地址后 `adr` 相对 PC 算地址，
同页内数据引用仍然正确——**位置无关**（PIC）。代价：不能跨页远引用、不能有绝对数据指针。

### 2.6.2 完整 ELF（按 PT_LOAD 映射）
加载器识别 `0x7f ELF` 魔数后：
1. 取 `e_entry` 作为入口；
2. 遍历每个 `PT_LOAD` 段；
3. 按页对齐把段映射进内存，权限按 `p_flags`（R/W/X）设置；
4. 从 `p_offset` 拷 `filesz` 字节；`memsz > filesz` 的差额清零（BSS，Block Started by Symbol，未初始化数据段）。

**加载器的能力边界**：教学加载器只处理 PT_LOAD、假设页对齐、无重定位、无动态链接。
真实 ELF 有几十种程序头类型、符号重定位、GOT（Global Offset Table，全局偏移表）/PLT、`PT_INTERP` 等。

### 2.6.3 拷贝进用户空间的绝对地址陷阱
把编译产物（含 `.rodata` 字符串）整体复制到**另一地址**运行时，代码里的绝对指针
（`ldr x0,=sym` 生成的地址常量）仍指向原链接地址，换空间后落到未映射页 → Data Abort。
两种解法：① 代码必须位置无关（PC 相对寻址）；② 加载地址必须等于链接地址。
（本项目早期用栈上逐字节拼串规避，回查 `phase5/kernel.c`。）

## 2.7 链接与重定位（概念层）
- **重定位**：`.o` 里的符号地址未定，链接器分配最终地址并回填。
  绝对寻址（`ldr x0,=sym`）回填完整 64 位；PC 相对（`bl`/`adr`）回填偏移。
- **链接地址 vs 加载地址**：链接地址 = 链接器假设程序要放的地址；加载地址 = 实际放的地址。
  若两者不同，绝对寻址全错——这是裸机最常见的"跑飞"原因。
- **为什么 `.text.boot` 必须排最前**（`phase5/linker.ld:12-15`）：CPU 从镜像首字节执行，
  第一字节必须是 `_start`。
- **用户程序独立链接**：单独以目标基址链接（如 `-Ttext 0x400000`），加载后入口/绝对地址
  与链接一致，才能用绝对寻址。

# 第 3 章 设备树（DTB / Flattened Device Tree）

## 3.1 为什么需要设备树
x86 有 PCI（Peripheral Component Interconnect，外设互连）/ACPI（Advanced Configuration and Power Interface，高级配置与电源接口）枚举，能"发现"硬件。ARM 没有统一总线枚举——内存多大、
串口/中断控制器地址都随开发板不同。固件把"板上有什么、在哪"写成一棵**设备树**，
启动时把地址放 `x0` 传给内核（`phase5/boot.S:10` 保存，`phase5/boot.S:72` 传 `kernel_main`）。
内核自己解析才知道在什么板上、内存多大、外设在哪。

## 3.2 FDT（Flattened Device Tree，扁平设备树）的物理布局
FDT（Flattened Device Tree）是紧凑二进制，三大块：

```
DTB 物理内存
├─ 头部 header（40 字节，全部大端 32 位整数）
├─ 保留内存块（reservation map，可选，项目跳过）
├─ structure block：节点/属性的 token 流（off_dt_struct 指向）
└─ strings block：属性名字符串池（off_dt_strings 指向）
```

### 3.2.1 header 字段（`phase1/dtb.c:9-20`）
| 偏移 | 字段 | 含义 |
|---|---|---|
| 0 | magic | `0xd00dfeed`（验证"这是 DTB"） |
| 4 | totalsize | 整个 DTB 字节数 |
| 8 | off_dt_struct | structure block 的偏移 |
| 12 | off_dt_strings | strings block 的偏移 |
| 16 | off_mem_rsvmap | 保留内存区偏移 |
| 20 | version | 格式版本（本项目≥17） |
| 24 | last_comp_version | 兼容最低版本 |
| 28 | boot_cpuid_phys | 引导 CPU 的物理 ID |
| 32 | size_dt_strings | 字符串块大小 |
| 36 | size_dt_struct | 结构块大小 |

### 3.2.2 structure block：token 流
每个 token 是**大端 32 位**。解析器 `dtb_get_memory` 顺序读：

| token | 值 | 后跟数据 | 对齐要求 |
|---|---|---|---|
| BEGIN_NODE | `0x1` | 节点名（NUL 结尾字符串） | 名字后按 4 字节对齐 |
| END_NODE | `0x2` | 无 | — |
| PROP | `0x3` | `len(4B) + nameoff(4B) + 数据(len)` | 数据后按 4 字节对齐 |
| NOP | `0x4` | 无 | — |
| END | `0x9` | 无（结束） | — |

### 3.2.3 PROP 的 nameoff 是什么
PROP 不内嵌属性名，而是给一个**指向 strings block 的偏移**（nameoff）。
解析时 `name = (char *)(strings_base + nameoff)`（`phase1/dtb.c:92`）。
字符串池去重是 FDT 压缩手段（多个节点共用"compatible"等名字）。

### 3.2.4 地址编码：cell 与 #address-cells
- **cell = 32 位**。设备树用大端整数数组表示地址/长度。
- 节点属性 `#address-cells`/`#size-cells` 声明"该节点的地址/长度占几个 cell"。
  QEMU virt 的根节点为 `2+2`：64 位地址 + 64 位长度。
- `memory@40000000` 节点的 `reg = [addr_hi, addr_lo, size_hi, size_lo]` = 16 字节。
  解析：`base = hi<<32|lo`，`size = hi<<32|lo`（`phase1/dtb.c:100-101`）。

### 3.2.5 大端与小端
ARM64 是小端，但 **FDT 强制所有多字节值大端**。
`be32()` 用 `__builtin_bswap32` 交换字节序（`phase1/dtb.c:28-33`）。
这是"协议固定端序"的典型——不管 CPU 什么端序，协议说自己是什么就得转换。

## 3.3 解析 memory 节点（通用流程 + 回查）
解析 DTB 定位内存范围的通用流程：
1. 验证 `magic == 0xd00dfeed`，确认为 DTB；
2. 读 header 的 `off_dt_struct` 定位 structure block 起点；
3. 顺序遍历 token：`BEGIN_NODE` 记录当前节点名，`PROP` 读取属性；
4. 匹配节点名以 `memory` 开头且属性名为 `reg` 的条目；
5. 按根节点 `#address-cells`/`#size-cells`（如 2+2）把 `reg` 的 cell 拼成 base/size；
6. 找不到返回错误。

注意两点（通用经验）：
- 节点全名带地址后缀（`memory@40000000`），匹配用**前缀**而非全等；
- `reg` 是几 cell，由父节点 `#address-cells`/`#size-cells` 决定，解析前必须先读这两个属性。
（本项目实现回查 `phase1/dtb.c:66-124`。）

## 3.4 引导期数据为什么必须提前搬移
内核启动时，固件把 DTB/initrd 放在 RAM 中并把地址传给内核（`x0`）。内核随后初始化
页分配器时，会把"内核映像之后的所有空闲内存"纳入管理——**包括 DTB 所在区域**。
若不提前搬移，分配器可能把这块内存分配出去并清零，之后读 DTB 就是全 0（magic 失败）。
所以内核应在内存管理启用前，把 DTB 拷到自己的安全缓冲（注意对齐），再用新地址解析。
（本项目实现回查 `phase1/dtb.c:53-64`。）

**更深的坑**：如果不清 DTB 就被覆盖，可能不是 magic 失败而是"假成功"——
恰好被别的数据填充成合法值。调试时若内存值怪异，先怀疑引导数据被踩。

## 3.5 FDT 对齐规则
- 节点名、属性数据都按 4 字节对齐（`(p + 3) & ~3`）；
- DTB 本身建议按 8 字节对齐（固件/加载器约定）。

# 第 4 章 裸机 C：volatile、属性、内联汇编、位运算

## 4.1 MMIO：内存映射 I/O

**是什么**：CPU 用"统一的地址空间"访问内存和外设。**外设的控制寄存器被映射到一段物理地址**，
读写这些地址就是在操作硬件（读/写寄存器），而不是读写 RAM——这叫**内存映射 I/O**
（Memory-mapped I/O，MMIO）。

**为什么 ARM 用 MMIO**：x86 有专门的 I/O 指令（`in`/`out`）区分"端口 I/O"与"内存 I/O"；
ARM 没有，一律用 load/store 访问，于是外设就"占用一段地址"。QEMU virt 的 UART 在
`0x09000000`、GIC 在 `0x08000000`——它们不是 RAM，是"被 MMU 映射、落在这段地址上的外设寄存器"。

**数据通路**：虚拟地址 → 页表翻译 → 物理地址 → 总线 → 外设寄存器。
内核必须先把外设物理地址映射进页表（Device 属性，见 1.4.3），否则访问直接 abort。

**与 RAM 访问的本质区别**：
| | RAM | MMIO 寄存器 |
|---|---|---|
| 读 | 返回存的值，无副作用 | **有副作用**：读 UART 的 DR 会从接收 FIFO 取数（消费数据） |
| 写 | 覆盖内存，无副作用 | **立即作用到硬件**：写 DR 就发出一个字符 |
| 缓存 | 可以（Normal） | **不能**（Device）——缓存副本会丢副作用、乱时序 |
| 顺序 | 无强制 | **次序即语义**：先写使能再写数据，顺序错就坏 |
| 合并 | 可 | **禁止**：两次写 DR 不能合成一次总线事务 |

**为什么必须 volatile**：编译器不知道这些地址是硬件寄存器。不加 `volatile`，它可能把
"连续两次写 DR"合并、把"读 FR 等状态"缓存成一次、把循环里对寄存器的写优化掉——
MMIO 全部失效。所以 `UART0_DR`/`UART0_FR` 都声明为 `volatile`（见 4.2 的 volatile 详解）。

**宽度与对齐**：外设寄存器是固定宽度（如 PL011 的 DR/FR 都是 32 位），访问要用对应宽度的
指针（`volatile unsigned int *`）。宽度用错或非对齐访问，轻则读到错位、重则硬件忽略或异常。

**与 DMA 的关系**：MMIO 是 CPU 逐条读写寄存器；DMA（Direct Memory Access，直接内存访问）
是外设自己读写 RAM、绕过 CPU。MMIO 适合低频控制/状态，DMA 适合大块传输（本项目未用）。

## 4.2 编译器的"优化模型"与 volatile
C 标准规定：对非 volatile 对象的读写，编译器可以随意合并、重排、缓存、删除
（只要"可观察行为"一致）。这在普通程序里是优化，在裸机里是灾难：

1. **MMIO 写合并**：连续两次写串口，编译器可能只写一次（漏字符）。
2. **MMIO 读缓存**：忙等读状态寄存器，编译器可能读一次就死循环。
3. **寄存器访问重排**：先写 GICD_CTLR 再写 ISENABLER，可能被换序（配置错乱）。

**解法**：`volatile` 告诉编译器"每次访问都必须真实发生、不得合并/重排/优化掉"。
项目里 `UART0_DR/UART0_FR`（`phase1/uart.c:5-6`）、`GICC_IAR/EOIR`（`phase5/irq.c:8-9`）
全部是 `*(volatile unsigned int *)addr`。

**忙等循环为什么必须 volatile**：
```c
while (UART0_FR & (1u << 5)) {}   // 若 FR 不是 volatile，编译器可能：
                                    // 读一次 → 死循环，或直接优化掉整个循环
```

**注意**：`volatile` 管"编译器不优化"，**不管硬件层面的缓存/乱序**。
MMIO 内存类型的 Device 属性（MAIR Attr1）才保证硬件不缓存不合并。
所以裸机 MMIO = `volatile`（编译器侧）+ Device 属性（硬件侧）双保险。

## 4.3 常用 GCC 属性
| 属性 | 作用 | 项目 | 原因 |
|---|---|---|---|
 | `aligned(4096)` | 变量 4KB 对齐 | 页表 `pg_l0/l1/l2_*`（`phase5/mm.c:61-64`） | MMU 要求页表基址 4KB 对齐，否则翻译错误/直接挂 |
 | `aligned(8)` | 8 字节对齐 | `dtb_copy`（`phase1/dtb.c:25`） | 结构按 8 字节读安全 |
 | `packed` | 取消结构体填充 | ELF 头/PHDR（`phase5/elf.c:22,33`） | 结构布局必须与文件字节精确一致，填充会错位 |
 | `section(".xxx")` | 放入指定节 | `.text.boot`（`phase5/boot.S:5`） | 控制链接布局 |
| `noreturn` | 声明函数不返回 | （`while(1)` 函数可加） | 编译器优化/警告 |

**packed 的代价**：取消对齐 → 未对齐访问可能变慢或（某些平台）异常。
但 ELF 文件本来就是紧凑字节流，packed 是对的。

## 4.4 内联汇编完整语法
```c
asm volatile(
    "模板字符串；多语句用 ';' 或 '\\n' 分隔"   // %0、%1… 引用操作数
    : 输出操作数列表      // "=r"(var)：var 写回，寄存器类型
    : 输入操作数列表      // "r"(expr)：expr 装入某寄存器
    : 破坏寄存器列表      // "memory" 或 "x0","x1"… 告诉编译器这些被改
);
```

### 4.4.1 约束（constraint）
| 约束 | 含义 |
|---|---|
| `"r"` | 通用寄存器（编译器任选） |
| `"w"` | 浮点/NEON 寄存器（本项目禁用） |
| `"i"`/`"I"` | 立即数（编译期常量） |
| `"m"` | 内存操作数 |
| `"+"` | 读+写（`"+r"`） |
| `"="` | 只写 |
| `"&"` | earlyclobber（输出在全部输入使用完之前就被写，防冲突） |

### 4.4.2 clobber 列表
`"memory"` 是**编译器内存屏障**：告诉编译器这条语句会改动任意内存，
之前的内存读写不得跨过它重排/缓存。这是"软件屏障"，对应硬件屏障（dsb/isb）是两回事：
- `asm volatile("" ::: "memory")` = 只加编译器屏障，不加硬件屏障；
- 项目里的 `asm volatile("dsb sy" ::: "memory")` = 两者都加。

### 4.4.3 寄存器绑定
```c
register long x8 asm("x8") = n;   // 绑定到具体寄存器，编译器不得改道
register long x0 asm("x0") = a0;
asm volatile("svc #0" : "+r"(x0) : "r"(x8) : "memory");
```
`phase5/syscall.c`/`phase5/kernel.c` 的 `raw_syscall` 用这套：参数进 x0-x2、调用号进 x8、`svc #0`。
`"+r"(x0)` 让返回值留在 x0 读回。

## 4.5 编译器内置函数
| 内置 | 用途 |
|---|---|
| `__builtin_bswap32/64` | 字节序反转（be32 用） |
| `__builtin_unreachable()` | 声明不可达（优化/防警告） |
| `__builtin_expect(expr,1)` | 分支预测提示（性能） |
| `__builtin_clz/ctz` | 数前导零/尾零 |
| `__builtin_memcpy` 等 | 内置内存操作（freestanding 也可用） |

## 4.6 位运算惯用法（读页表/页分配代码必会）
| 表达式 | 含义 | 项目 |
|---|---|---|
| `p & ~0xFFFUL` | 清低 12 位 = 取 4KB 页基址 | 全文各 phase 的 `mm.c`/`proc.c` 的 `& ~0xFFFUL` |
| `(va >> 21) & 0x1FF` | L2 索引（2MB 粒度） | `map_page` |
| `(va >> 12) & 0x1FF` | L3 索引（4KB 粒度） | `map_page` |
| `(v + 4095) & ~4095UL` | 向上对齐到 4KB | `mm_init align_up` |
| `(p + 3) & ~3UL` | 向上对齐到 4 字节 | `phase1/dtb.c` token 对齐 |
| `(1UL << 6)` | 构造 AP=EL0 位 | `map_page` 调用 |
| `x >> 26 & 0x3F` | 提取 ESR 的 EC 字段 | `phase5/kernel.c` |

**为什么 `& ~0xFFFUL` 而不是 `& 0xFFFFFFFFFFFFF000`**：短且对任意 64 位输入正确；
清低 12 位就是页对齐。

## 4.7 freestanding（无 libc）注意事项
- **没有**：`stdio`/`stdlib`/`string`/`malloc`/`printf`/启动代码。
- 手写替代：`phase1/kprintf`（格式化）、`str_eq`（`phase1/dtb.c:36-43`）、页分配器、堆分配器。
- 全局变量在 `.bss`，**初值靠 `phase5/boot.S` 清零**——不保证 QEMU 冷启动给零。
- 编译选项：`-ffreestanding`（不用标准库头/不自动进 main），`-nostdlib`（不链接 libc/启动代码）。
- **`-lgcc`**：链接编译器运行时库（`__aeabi_*`、64 位除法 `__aeabi_ldivmod` 等），
  因为裸机没有 libgcc 之外的 libc 提供这些。若代码出现除法、`__udivdi3` 未定义，
  缺的就是它。

## 4.8 指针与整数转换
裸机里"地址"就是普通整数：
```c
#define UART0_DR (*(volatile unsigned int *)0x09000000UL)  // 整数→指针→解引用
unsigned long paddr = (unsigned long)pt;                    // 指针→整数
```
`alloc_page` 返回 `unsigned long`（物理地址），用时再 `(unsigned long *)paddr` 转换
（`phase5/mm.c:24` 把它当链表结点写入指针）。整数与指针同宽（AArch64 都是 64 位），
直接转换是安全且有意的。

# 第 5 章 操作系统原理（通用原理 + 项目回查）

## 5.1 启动流程（通用：从上电到进 C 的必经阶段）

| 阶段 | 做了什么 | 回查 |
|---|---|---|
| 上电 | CPU 从高特权级开始，`x0` = DTB 地址 | `phase5/boot.S` |
| 早期汇编 | 多核停车、判断 EL、降 EL、清 BSS、内核栈、装向量表 | `phase5/boot.S` |
| 架构初始化 | MMU/页表/MAIR/TCR | `phase1/mm.c` |
| 堆 | kmalloc/kfree | `phase1/heap.c` |
| 中断 | 中断控制器初始化、定时器 | `phase2/gic.c`/`phase2/timer.c` |
| 进程/线程 | 创建/切换/调度/退出 | `phase5/proc.c` `phase5/sched.S` |
| 系统调用 | SVC 陷入分发 | `phase5/syscall.c` `phase5/vectors.S` |

**早期汇编每步为什么**：
1. **多核停车**：`mpidr_el1[1:0]`（MPIDR，Multiprocessor Affinity Register，多核亲和寄存器）是核号（`phase5/boot.S:14-15`），非 0 核 `wfe` 死等。
   为什么：多核同时初始化共享变量（BSS、页表）会竞争；先单核跑通最简单。
2. **降 EL**：固件可能在 EL2 启动。EL1 内核不该跑在 EL2（特权高、行为不同）。
   `drop_to_el1` 用标准"eret 模板"（设 HCR/ELR/SPSR → eret）。
3. **清 BSS**：`.bss` 变量初值必须 0（C 语义），硬件不保证。`__bss_start→__bss_end` 逐 8 字节写 0
   （`phase5/boot.S:51-59`）。
4. **内核栈**：C 函数要栈。`sp = stack_top`（`phase5/linker.ld` 里 `.bss` 尾部预留 64KB）。
5. **装向量表**：`VBAR_EL1 = exception_vectors` + `isb`——不装的话异常直接进默认地址（可能死循环）。
6. **调 C**：`bl kernel_main(dtb)`。

## 5.2 中断处理（GIC + 向量表 + 现场保存）

### 5.2.1 中断底层原理：从外设到 CPU 到软件的硬件全链路

**① 中断 vs 异常：异步 vs 同步**
"异常"是处理器状态改变事件的统称，分两类：
- **同步异常**：与当前正在执行的指令直接相关（`svc`、未定义指令、Data/Instr Abort）——当前指令自己触发。
- **异步异常**：与当前指令无关的外部事件——IRQ/FIQ/SError，任何指令都可能被它打断。

**中断（IRQ/FIQ）就是"异步异常"**。区分方法：看 `ELR` 指向——同步异常时 `ELR` 指向
出问题的那条指令（或其紧邻）；异步中断时 `ELR` 指向"执行流中间被打断的那条指令"。

**② 四个异常来源**（AArch64）
| 来源 | 类型 | 触发 | 屏蔽位 |
|---|---|---|---|
| 同步异常 | 同步 | svc / undef / abort（与指令绑定） | 不可屏蔽 |
| SError | 异步 | 外部系统错误（总线/互连） | PSTATE.A |
| IRQ | 异步 | 普通外设中断 | PSTATE.I |
| FIQ | 异步 | 快速中断 | PSTATE.F |

**③ 一个 IRQ 的完整硬件路径**（逐段）
```
外设到点/事件 → 中断线拉高 → GIC Distributor
  → Distributor：使能 + 未屏蔽的中断进入 pending，按优先级仲裁
  → 选出"最高优先级 pending" → 通知该核的 CPU Interface
  → CPU Interface：与 PMR 比较，达标 → 拉高 CPU 的 IRQ 线
  → CPU：查 PSTATE.I —— I=0 响应 / I=1 保持 pending 等 I 清零
  → 硬件原子完成 entry：
     ① ELR = 被打断的 PC；② SPSR = PSTATE 快照
     ③ PSTATE.DAIF 同类位自动置 1（防重入）
     ④ 切到目标 EL 的 SP（本项目 SP_EL1）
     ⑤ PC = VBAR + 槽位偏移（EL0 被打断→0x480；EL1 被打断→0x280）
  → 软件入口（SAVE 宏）压 31 个通用寄存器 → 调 C 处理函数
```

**④ GIC 中断状态机（为什么天然防重入）**
每个中断在 GIC 里四态：
| 状态 | 含义 |
|---|---|
| inactive | 空闲 |
| pending | 已到，等 CPU 响应 |
| active | 已被 CPU 确认（读过 IAR），处理中 |
| active-and-pending | 处理中又触发了一次 |

关键：**读 `GICC_IAR` 的瞬间**，GIC 把该中断 pending→active 并交给 CPU；中断处于 active
期间 GIC **不会再次转发**它——天然防重入。写 `GICC_EOIR` 后才回 inactive。

**⑤ 为什么是"读 IAR → 处理 → 写 EOIR"三段**
- 读 `IAR` = acknowledge（确认并领取中断号，同时状态转 active）
- 中间 = 处理（此时中断已"锁定"不会重入）
- 写 `EOIR` = complete（宣布处理完，回 inactive）
**漏写 EOIR**：中断一直停在 active，GIC 认为没处理完 → 该中断不再转发 → **中断"消失"**。
这是本项目 phase2 的经典坑（`irq.c` 末尾必须 EOIR）。

**⑥ DAIF 自动屏蔽、嵌套与抢占**
- 异常 entry 时硬件自动把对应 mask 位置 1（IRQ 进来 → I 自动=1），处理期间同类中断被屏蔽。
- 想支持**中断嵌套**（高优先级打断低优先级处理）：在低优先级处理函数里手动 `daifclr #2`
  开 IRQ——但要求栈足够深、现场按"每层一份"正确保存，复杂度高。
- 本项目**不嵌套**：整个 IRQ 处理保持 I=1，处理完才恢复。简单正确。
- 注意：I=1 只屏蔽 IRQ，**不屏蔽同步异常**——中断处理期间若发生 Data Abort，走 0x200 槽
  （EL1 同步），不会被吞掉。

**⑦ 中断延迟（interrupt latency）**
外设触发 → 软件第一条处理指令的时间 = GIC 仲裁 + CPU 判断 + entry 固定开销
（保存 ELR/SPSR、切 SP、跳向量）。向量入口只是 `b` 跳转 + 压栈，开销小。
影响因素：I 位是否屏蔽、GIC 优先级、缓存/取指。本项目不追求低延迟，理解概念即可。

**⑧ 中断与调度：时钟中断是"时间片"的来源**
定时器到点 → 中断 → 处理函数里 `schedule()` → 切走当前任务。这是**抢占式调度**的基础：
任务不必主动让出，时间片到自动被换下。中断处理运行在"被打断任务的上下文"（用它的内核栈），
所以 `schedule` 切走的 next 会在恢复现场时回到自己的上下文。

**⑨ 为什么 UART 用轮询、定时器用中断**
- 输出是低频主动操作：轮询等 TXFF 清空开销可忽略，简单可靠。
- 定时器是"周期性后台动作"：必须打断当前执行才能计时 → 只能中断。
- 原则：**主动、低频 → 轮询；异步、后台 → 中断**。

### 5.2.2 中断完整路径
```
外设（如定时器触发）
 → GIC Distributor（记录 pending）
 → CPU Interface（向 CPU 发 IRQ 信号）
 → CPU 硬件：PC 跳到 VBAR_EL1+0x480（EL0 IRQ 槽），DAIF.I 置 1
 → 入口保存现场（寄存器全部入栈）
 → 中断处理：读 GICC_IAR 得中断号 → 分发处理
 → 写 GICC_EOIR 通知 GIC"处理完"
 → 恢复现场
 → eret 返回被中断点
```

### 5.2.3 GIC 概念（GICv2）
GIC = **Generic Interrupt Controller，通用中断控制器**——ARM 平台的中断仲裁硬件。
- **Distributor（GICD，Generic Interrupt Controller Distributor，分发器）**：总闸。每个中断有：
  使能（`ISENABLER`，Interrupt Set-Enable，中断使能）、挂起（`ICPENDR`，Interrupt Clear-Pending，清挂起）、
  优先级（`IPRIORITYR`，Interrupt Priority，中断优先级）、目标路由（`ITARGETSR`，Interrupt Targets，路由到哪个核）、
  触发类型（`ICFGR`，Interrupt Configuration，电平/边沿）。
- **CPU Interface（GICC，Generic Interrupt Controller CPU Interface，CPU 接口）**：每核一个。核心寄存器：
  - `GICC_IAR`（Interrupt Acknowledge Register，中断确认寄存器，读）：读出"当前该处理的中断号"，读它也确认中断送达；
  - `GICC_EOIR`（End of Interrupt Register，中断结束寄存器，写）：写回中断号，通知"处理完毕"——**漏写 EOIR 会导致中断不再触发**；
  - `GICC_PMR`（Priority Mask Register，优先级掩码寄存器）：低于此值的中断被忽略；`GICC_CTLR`：使能 CPU 接口。
- **中断号**：SGI 0-15（Software Generated Interrupt，软件生成中断，核间通信）、
  PPI 16-31（Private Peripheral Interrupt，私有外设中断，每核私有）、
  SPI 32+（Shared Peripheral Interrupt，共享外设中断，多核共享）。

**GIC 初始化的一般顺序**（本项目回查 `phase2/gic.c`）：
```
关 Distributor（GICD_CTLR=0）→ 配置使能/优先级 → 开 Distributor（GICD_CTLR=3）
→ 开 CPU 接口（GICC_CTLR=1）→ 设优先级掩码（GICC_PMR=0xFF）
```

**ISENABLER 位计算**：`ISENABLER(n) = 0x100 + 4*n`，每个寄存器管 32 个中断。
中断号 irq → `n = irq>>5`、`bit = irq&31`。

### 5.2.4 为什么现场要保存全部寄存器
中断会把正在运行的任何程序打断。程序可能运行到任意指令（寄存器都有活值）。
不保存/恢复，返回后程序看到寄存器被内核改过 → 崩溃。所以 SAVE 保存 34 个寄存器
（31 通用 + sp + pc + pstate），RESTORE 完全恢复再 eret。

### 5.2.5 定时器与时间片
- `CNTFRQ_EL0` = 62.5MHz（QEMU）。
- `tval = freq * ms / 1000`（100ms → 6,250,000）。
- 写 `CNTV_TVAL_EL0` + `CNTV_CTL_EL0=1` 使能。
- 每次 IRQ 里 `timer_reload` 重装 tval = 周期心跳。
- 心跳调用 `schedule()` → 时间片轮转调度。
- **时钟中断是"时间片"的来源**：没有它，`thread_yield` 只能主动让出。

## 5.3 上下文切换与调度

### 5.3.1 为什么只保存 callee-saved
见 1.1.2：切换是"函数调用边界"，x0-x18 本就无跨调用存活义务。
`cpu_switch_to(prev,next)` 只需存/取 x19-x28 + fp + sp + lr。

### 5.3.2 上下文结构：保存 callee-saved 寄存器
切换函数 `cpu_switch_to(prev,next)` 把 callee-saved 寄存器写入 prev 的上下文结构，
再读 next 的上下文结构恢复。结构布局按实现而定（回查 `phase3/4/5 sched.S`）：
```
struct cpu_context {
    x19, x20, ... x28, fp, sp, pc   /* 都是 64 位，顺序由汇编的 stp 偏移决定 */
};
```
汇编侧要点：
- 用 `stp` 成对存相邻寄存器（省偏移）；`sp` 先暂存到临时寄存器再写；
- `pc` 槽实际存的是 `x30`（lr）：`ret` 跳到它，等价于"上次停下的下一条指令"。

**第一次切入 vs 后续切入**：
- 后续：`pc` = 上次被 `cpu_switch_to` 保存的返回地址，`ret` 回到上次停下的地方。
- 首次：`pc` = 新任务入口（如 `thread_start`），参数经 `x19` 传入。

### 5.3.3 调度器（轮转调度的通用形态）
```
schedule():
  cur = 当前任务
  从 cur 的下一个开始找 RUNNABLE 任务
  找到：next 置 RUNNING；prev（若仍 RUNNING）置 RUNNABLE
        （有地址空间的还要切页表 + 刷 TLB）
        cpu_switch_to(prev,next)
  没找到：直接返回（保持 current）
```
**调用时机**：定时器 IRQ 里（时间片到）；任务主动退出时；等待子进程等阻塞场景。
**为什么 IRQ 里能安全调度**：中断处理在已保存现场、IRQ 关闭（DAIF.I=1）状态下执行，
schedule 切走的 next 会在中断返回路径恢复自己的现场——对 next 来说就像"上次被打断后继续"。

### 5.3.4 线程状态机
| 状态 | 含义 | 转换 |
|---|---|---|
| FREE | 槽位空 | → RUNNABLE（创建） |
| RUNNABLE | 就绪，等待 CPU | → RUNNING（schedule 选中） |
| RUNNING | 正在跑 | → RUNNABLE（时间片到/让出）；→ ZOMBIE（退出） |
| ZOMBIE | 已退出，资源待回收 | → FREE（wait 收割） |

### 5.3.5 线程退出与 use-after-free（经典坑）
`thread_exit` 不能释放**自己正在使用的内核栈**——free 后继续访问就是 use-after-free
（崩溃或内存被别的东西用坏）。通用解法（本项目回查 `phase5/proc.c`，从单栈演化为链表）：
1. 退出时把栈记入全局 `zombie_stacks` 链表（`zombie_push`）；
2. 立即关中断 + `schedule()` 切走，绝不在退出线程栈上操作；
3. **下一个获得 CPU 的线程**在切入时，把 `zombie_stacks` 里的栈统一释放。
这样"退出的栈"总是由"别的人"在"不是那块栈"的上下文里释放，安全。

## 5.4 进程与内存隔离

### 5.4.1 进程 = 线程 + 地址空间
进程在实现上 = 执行上下文（寄存器现场/内核栈/调度状态）+ **独立地址空间**。
教学内核用一份 `task_struct` 同时表达两者（回查 `phase5/proc.c`），
真实内核把它拆为 `task_struct`（调度/进程）与 `mm_struct`（地址空间），
以便线程共享 mm、进程各自独立 mm。

### 5.4.2 用户地址空间布局（通用模式）
```
高地址  内核映射（TTBR1 共享，高权限，仅 EL1 可写）
低地址  用户代码页（4KB，EL0）
        用户数据/堆
        用户栈
```
- 用户地址空间与内核地址空间**分半**：低半（TTBR0）每进程私有，高半（TTBR1）所有进程共享
  内核映射。这样切换进程只需换 TTBR0（`phase5/mm.c:124-141`）。
- 页表是**懒分配**：`map_page` 沿 L0→L1→L2→L3 下钻，缺中间级就现场分配（`phase5/mm.c:168-187`）。

### 5.4.3 切换地址空间（进程切换的关键）
进程切换时若 next 有自己的地址空间：
```
msr ttbr0_el1, next->pg_dir    // 换用户空间页表
tlbi vmalle1; dsb sy; isb;     // 刷 TLB
cpu_switch_to(prev,next)
```
**为什么每次都要刷 TLB**：TTBR0 换了，旧的 VA→PA 缓存可能指向旧进程物理页。
不刷 → 新进程可能看到旧进程内存（安全/正确性双重问题）。

### 5.4.4 fork 的两种语义
- **全复制**（教学初版）：沿父页表逐页复制内容到子页表。
  简单正确，但慢；且中途失败要回滚已复制页（记录清单逐个释放），
  否则泄漏——注意回滚只能释放子进程自己的页，误放父进程页会双 free。
- **写时复制（Copy-On-Write，COW）**（真实内核）：父子共享页表项置只读 + COW 标记，
  首次写时缺页复制。fork 秒回，代价是缺页路径变复杂。
  （本项目 COW 在 P10 实施，规划见 `openspec/changes/geos-p10-cow`。）

### 5.4.5 exec：替换镜像
- 释放旧代码页，保留/重建用户栈页；
- 载入新镜像（ELF 或扁平），重设 `pc`（新入口）、`sp`（用户栈顶）；
- 刷 TLB 让新页表生效；返回用户态后从新入口执行。
- **失败语义**：加载/分配失败时**不破坏原现场**（先判断再修改，回查 `phase5/proc.c sys_exec`）。

### 5.4.6 wait 与收割（僵尸生命周期）
- `wait`：扫描子进程，遇 ZOMBIE 就回收其资源（内核栈、页表/数据页），置 FREE，返回 tid；
- 无子进程返回错误；有但未退出则调度让出等待。
- **僵尸/孤儿**：退出时置 ZOMBIE 但不立即回收，`exit_code` 留给父进程读；
  孤儿（父先退）收养给 init 进程。保证 ZOMBIE 总有父可收割，不会永远泄漏。

## 5.5 系统调用（Linux 风格 ABI）

```
用户 EL0                          内核 EL1
mov x8,#64   ← 调用号              handle_syscall(regs):
mov x0, fd   ← 参数1                 switch(regs->x[8]):
mov x1, buf  ← 参数2                    write: 读 regs->x[0..2]
mov x2, len  ← 参数3
svc #0       → 异常 → 0x400 槽            ...
                SAVE_EL0             regs->x[0] = ret   ← 返回值
                handle_syscall       返回后 eret → x0=ret
                RESTORE_EL0
```
- **调用号放 x8**（Linux 惯例）：`phase5/syscall.c` 用 `regs->x[8]` 取。
- **参数在 x0-x2**（教学内核只用前几个；AAPCS64/Linux 完整 ABI 前 8 个参数在 x0-x7，第 9 个起入栈）。
- **返回值写回 `regs->x[0]`**：`eret` 后用户读 x0 即结果（`phase5/syscall.c:51`）。
- **`svc #0` 的立即数被忽略**——`x8` 才是调用号（这是常见误解）。
- `raw_syscall`（`phase5/kernel.c`）用内联汇编封装，C 用户程序（init_user）直接调。

## 5.6 同步与并发（单核：关中断当锁）

裸机单核下，"原子"就是"关中断"：
```c
irq_disable();   // msr daifset,#2  → 时钟 IRQ 不再进来
...临界区...
irq_enable();    // msr daifclr,#2
```
**为什么这够用**：单核上能被并发打断的只有中断。关中断 = 独占 CPU 直到重开。
**局限**：多核下关中断只关本核（其他核照常访问共享内存），需要真锁（自旋锁/信号量）。
（教学单核版用关中断，`phase5/proc.c:120-121`；多核改造见 `openspec/changes/geos-p11-smp`。）

## 5.7 教学内核 vs 真实内核的差距
| 方面 | 教学内核 | 真实内核 |
|---|---|---|
| 调度 | 全局数组 + 轮转 | 多级队列、优先级、CFS（Completely Fair Scheduler，完全公平调度器） |
| 内存 | 固定映射，无虚拟内存 | 交换、mmap、写时复制 |
| fork | 全复制 | COW（页表共享 + 只读陷阱） |
| 同步 | 关中断 | 自旋锁/信号量/RCU（Read-Copy Update，读-复制-更新） |
| 文件/设备 | 无 | VFS（Virtual File System，虚拟文件系统）/驱动模型 |
| 中断 | 单处理器、无嵌套 | 多核、可重入、bottom-half |

## 5.8 用户态地基（通用概念）

让"用 gcc 编译的真 C 程序"在内核上跑起来，需要的用户态地基概念：

### 5.8.1 用户态异常：隔离而不是死机
用户态产生同步异常（数据/指令 abort）时，内核应**终止该进程**（打印定位信息 → 回收资源 →
调度切走），而不是死机——这是"用户态 = 可牺牲"的隔离模型。内核态 fault 仍应停机（内核错不可恢复）。
实现上依据 `SPSR_EL1.M[3:2]` 区分 EL0/EL1 来源（EC 编码见第 1.3 节）。
**回收时机**：被杀进程的内核栈是"当前正在执行的栈"、页表仍被 TTBR0 指向，当场释放会踩坏
正用资源。通用做法：置"待回收"状态，`schedule()` 切到别的任务后再统一 free，避免二次释放
（机理同 5.3.5 的僵尸栈延迟回收）。

### 5.8.2 ABI 初始栈布局（AAPCS64 / ELF 约定）
程序启动时内核按约定构造初始用户栈（Linux/ELF ABI）：
```
字符串区（argv/envp 的字符本体）
auxv: AT_NULL（8 字节 0）
envp[] + NULL 结尾
argv[] + NULL 结尾
argc
↑ 初始 sp（16 字节对齐）
```
用户 `_start`：`x0=sp`、`argv=sp+8`、`argc=[sp]`，然后跳 C 的 `main(argc,argv)`。
注意字符串在**高地址**、指针数组在**低地址**；sp 必须 16 字节对齐（AAPCS64）。

### 5.8.3 execve 传参
`execve(path, argv, envp)`：先把用户 argv/envp 逐项拷进内核缓冲，再构造新栈，
重设 `pc`/`sp`。**顺序**：先拷参数（可 `-EFAULT`），再在**全新页表**里备好新镜像与
新栈（可 `-ENOMEM`），全部成功后**最后**释放旧页表并切换 `ttbr0`——任一失败点旧程序
都原样运行。为何不用旧页表就地改：新镜像的段会落在旧代码页上，就地映射会覆盖旧 PTE（Page Table Entry，页表项）
并泄漏旧页；先备好再整体换页表，`free_user_pgdir(旧)` 一次回收代码/栈/堆，干净无泄漏。

### 5.8.4 CPACR_EL1 / FPU
ARM64 默认禁浮点（访 FP 寄存器触发异常）。`CPACR_EL1.FPEN=11` 放行 EL0/EL1 浮点。
内核要保存/恢复浮点现场（q0-q31 + fpcr + fpsr）。**关键前提**：内核编译带
`-mgeneral-regs-only` 永不碰 FP，则切走时的 FP 寄存器就是纯用户状态。
进阶（lazy）：首次用 FP 再 trap 保存，省内存但需"首用陷阱"分发。

### 5.8.5 brk 堆
`brk` 是调整进程堆顶的系统调用：`brk(0)` 查询；增长按页映射（EL0 RW）；
收缩释放页；低于堆底拒绝。fork 继承堆范围与全部用户页；exec 重置堆。
最小实现只需记录堆底/堆顶，不建 VMA（Virtual Memory Area，虚拟内存区域；复杂化见 P10/P12 的 VMA 抽象）。

### 5.8.6 copy_from_user / copy_to_user
内核读/写用户内存前必须先校验：该 VA 在当前进程页表中**确实映射**为 EL0 可访问的页，
否则返回 `-EFAULT`。内核（EL1）访问 EL0 页不受 AP 限制，故校验通过后可直接逐字节拷贝。
真实 Linux 用"异常表 fixup"（访问时捕获 fault 修正），教学版用范围预校验，更直观。

### 5.8.7 系统调用表 + 负 errno
syscall 分发从 `switch` 改为查表（C99 指定初始化器），越界/未实现项返回 `-ENOSYS`。
返回值统一**负 errno**（Linux 风格）：成功 `>=0`，失败为负值
（`-EFAULT`/`-ENOSYS`/`-EBADF`/`-ENOMEM`/`-ECHILD`/`-ENOENT`）。
用户侧约定：`ret<0 → errno=-ret, return -1`。

### 5.8.8 异常返回必须"寄存器全保真"
返回路径除了恢复 31 个通用寄存器，还要把 ELR（返回地址）、SPSR（返回时 PSTATE）、
`sp_el0` 写回系统寄存器。**陷阱**：若用 `ldp x1,x2,[sp,...]` 之类把 ELR/SPSR
从栈装入**用户寄存器**再写系统寄存器，会把用户 x1/x2 覆盖成 pc/pstate——用户代码若
依赖这些寄存器（如系统调用内联进程序），返回后行为即错。
正确做法：用临时寄存器写系统寄存器后，**最后**从栈重新载入用户相应寄存器。

## 5.9 用户侧 C 库（通用概念）

用户程序要写 `printf/malloc/strlen` 而不是裸 `svc`，需要一个最小 C 库。
它不是"内核的一部分"，而是**与内核 ABI 对接的用户态运行库**；本节讲通用机制。

### 5.9.1 crt0：C 运行时启动
`crt0`（C runtime startup，C 运行时启动例程）是链接器入口 `_start`，职责固定：
① 从内核构造的初始栈取 `argc/argv`；② **清零 `.bss`**（C 标准要求未初始化全局为 0，
内核不保证）；③ 调 `main(argc, argv)`；④ 用 `main` 返回值调 `exit`。
为什么必须自己清 BSS：ELF 加载器通常只保证 `p_filesz` 内的文件字节，`p_memsz`
多出的零填充依赖页分配清零——但这是**内核实现细节**，可移植的程序启动代码不能依赖它。
BSS 边界由链接脚本导出符号（`__bss_start/__bss_end`）提供。
回查：`phase7/user/mini_crt0.S:1`、`phase7/user/user.ld:1`。

### 5.9.2 系统调用封装与 errno 契约
用户库提供两类入口：**裸 `syscall(n, a0..a3)`**（寄存器映射：x8=号，x0..x3=参数，
`svc #0`）与**带类型 wrapper**（`write/brk/exit...`）。契约在 wrapper 统一落实：
内核返回负 errno → `errno = -ret; return -1`；成功原样返回。
为什么分两层：`syscall` 保持 ABI 中立（可测、可扩展），wrapper 才承担 POSIX 语义；
所有 wrapper 共用一个翻译函数，避免各处漏判。`exit` 必须 `noreturn`（内核置僵尸并切走）。
回查：`phase7/user/mini_syscall.S:1`、`phase7/user/mini_syscall.c:12`。

### 5.9.3 printf：格式化到缓冲再输出
最小 `vsnprintf` 的核心是"输出游标"：**计数永远递增**（返回值语义是"本应写多少"），
只有空间足够才真正落字节，最后强写 NUL。数字转换先逆序进小缓冲（取模得低位），
再按 符号→前缀→零填充→数字 的顺序输出；宽度对齐分左/右与 `0` 填充。
关键陷阱：`va_arg` 的类型必须与提升规则一致（`%d` 取 `int`、`%u/%x` 取 `unsigned int`、
`%p` 取 `void*`）；统一按 `long` 取会在小端栈上读错位。
无缓冲 `printf` = 格式化到栈缓冲 + 一次 `write(1,...)`；缓冲/文件属 VFS 层。
回查：`phase7/user/mini_stdio.c:54`、`phase7/user/mini_stdio.c:27`。

### 5.9.4 malloc：空闲链表算法
基于 `brk`（调整堆顶）的显式空闲链表：块头 `{size,next,free}`，数据区 8 字节对齐。
`malloc` 首次适配；剩余空间够"头 + 最小数据"才分裂；`free` 置空闲并向后合并相邻块。
`calloc` = malloc + 清零（先做乘法溢出检查）；`realloc` 原块够大就原地复用，
否则 malloc + memcpy + free。为什么不用纯 bump：没有 free 复用会很快耗尽堆。
为什么只向后合并：链表按地址递增，向后合并已能收敛碎片，实现简单。
回查：`phase7/user/mini_stdlib.c:24`、`phase7/user/mini_stdlib.c:50`、`phase7/user/mini_stdlib.c:75`。

### 5.9.5 string 惯用法
`strlen` 数到 NUL；`strcmp/strncmp` 比较必须转 `unsigned char`（`char` 符号性由实现定义，
直接相减会翻转非 ASCII 字节的大小关系）；`memcpy` 要求不重叠，`memmove` 按
`dst<src` 正向、否则反向复制以支持重叠。这些函数常被编译器内建优化，
自写 libc 应加 `-fno-builtin`，确保链接到自己的实现。
回查：`phase7/user/mini_string.c:7`。

## 5.10 文件系统（通用概念）

用户程序要"按路径读文件、exec 程序"，内核需要一个文件子系统。
本节讲通用机制：fd 与打开文件对象、VFS 的 ops 抽象、initramfs/cpio、exec-by-path、fstat/isatty。

### 5.10.1 文件描述符与 file 对象
进程的 `fd` 是小整数，索引一张**每进程 fd 表**；表中每项指向内核的**打开文件对象**
（`struct file`），对象里才有读写偏移、后端指针与引用计数。
关键区分：`fd` 是进程私有的"句柄"，`file` 对象可以被多个 fd / 多个进程共享。
`fork` 的 Unix 语义：复制 fd 表，但**父子指向同一 file 对象**（共享偏移）；
`close` 只是把 fd 槽置空并减引用计数，归零才释放对象。若做成"fork 深拷贝 file"，
父子读同一文件会互相独立推进——那不是 Unix 语义。
`0/1/2` 约定为标准输入/输出/错误，通常指向同一个终端字符设备。
回查：`phase8/vfs.h:1`、`phase8/vfs.c:1`、`phase8/proc.h:1`。

### 5.10.2 VFS 与 file_ops 抽象
VFS（Virtual File System，虚拟文件系统）用统一的函数表隔离"上层系统调用"与
"下层具体后端"：`file_ops = {read, write, lseek, fstat}`。
`open` 根据路径选择后端并返回 file 对象；`read/write/...` 只调用 `file->ops`。
这样 console 设备与只读归档文件可以共用同一套 open/read/write/close 代码；
新增设备/文件系统只需实现一张 ops 表（Linux `file_operations` 的简化版）。
设计要点：偏移放在 file 对象而非 fd 表；字符设备 `lseek` 返回 `-ESPIPE`；
只读文件系统写操作返回 `-EROFS`。
回查：`phase8/vfs.c:1`、`phase8/syscall.c:1`。

### 5.10.3 initramfs 与 cpio newc 格式
initramfs（initial RAM filesystem，初始内存文件系统）是启动时随内核加载的只读归档。
cpio 的 `newc` 格式是纯 ASCII 头 + 原始数据：
110 字节头 = 6 字节 magic `070701` + 13 个 **8 字符十六进制**字段
（ino/mode/uid/gid/nlink/mtime/filesize/dev*/namesize/check）；
随后是名字（namesize 含 NUL），4 字节对齐后是文件数据，再 4 字节对齐进入下一项；
名字 `TRAILER!!!` 表示结束。
解析要点：hex 字段要自己转换；所有 offset/length 必须做上界检查；
只收常规文件时用 `mode & S_IFMT`。归档里的路径可带或不带前导 `/`，
查找层应做归一化。构建侧用真实 `cpio -o -H newc` 生成，便于与通用工具互验。
回查：`phase8/initramfs.c:1`、`phase8/tools/mkinitramfs.py:1`。

### 5.10.4 exec-by-path
`execve(path, argv, envp)` 的 path 应由 VFS 解析：先把用户路径拷进内核，
查文件系统得到 ELF 字节源（地址+长度），再交给 ELF 加载器。
加载器只应依赖"字节源"，而不是某个全局数组——这样"程序从文件来"才成立。
工程上常保留一个嵌入数组作为引导回退（initramfs 尚未就绪/损坏时使用），
但主路径必须是文件系统。exec 成功后新镜像替换当前进程，fd 表按 Unix 语义默认保留
（本教学实现也在 exec 时保留 fd，仅重置堆）。
回查：`phase8/proc.c:1`（`sys_execve`）。

### 5.10.5 fstat / isatty 约定
`fstat` 返回最小元数据：`st_mode`（类型+权限）与 `st_size`。
POSIX 类型位：`S_IFCHR=0020000`（字符设备）、`S_IFREG=0100000`（常规文件）；
判断 tty 就是 `(st_mode & S_IFMT) == S_IFCHR`。
`isatty(fd)` 不是系统调用，而是 libc 用 `fstat` 组合出来的；
它决定 stdio 是否可采用行缓冲。用户/内核的 `struct stat` 布局必须一致，
否则 `copy_to_user` 后字段错位。
回查：`phase8/vfs.h:1`、`phase8/user/mini_syscall.c:1`。

## 5.11 信号机制（通用概念）

信号是"异常/事件"与"进程上下文"的交汇：内核不能直接调用用户函数，只能
**保存现场 → 改 PC 指向 handler → eret**；handler 返回后再由内核恢复现场。
本节讲 pending/mask/handler、递达点、信号帧与 trampoline、默认动作与 fault 映射。

### 5.11.1 pending / mask / handler 三元组
每个进程维护三样东西：
- **pending**：已发送但尚未处理的信号集合（位图，1<<signum）；
- **mask**（信号屏蔽字）：暂时不递达的信号集合；
- **handler 表**：每个信号的处置——默认动作（SIG_DFL）、忽略（SIG_IGN）或用户函数地址。
发送信号（`kill`/`raise`/fault）只做 `pending |= bit`，不立即跳转；
递达（delivery）发生在安全时机：`pending & ~mask` 非空时。
`SIGKILL`（杀进程）与 `SIGSTOP`（暂停）必须**不可捕获、不可屏蔽**：
安装 handler 返回错误，mask 中对应位强制为 0。
回查：`phase9/signal.h:1`、`phase9/signal.c:1`、`phase9/proc.h:1`。

### 5.11.2 递达点与异步语义
信号是异步事件，但内核只能在"确定可以安全改写用户现场"的点递达：
① 系统调用返回用户态前；② 中断返回用户态前；③ 调度切入用户任务时。
这些点的共同特征：内核栈上有完整的 `pt_regs`，且即将 `eret` 到 EL0。
在任意内核调用栈深处直接跳 handler 是危险的（现场不完整、栈不可控）。
教学内核只在返回 EL0 前统一检查，因此"发送"到"处理"之间可能有一个时间窗；
真实内核还会在更多抢占点检查，但原则相同。
回查：`phase9/vectors.S:1`（`common_sync_el0`/`common_irq_el0`/`ret_from_fork`）。

### 5.11.3 信号帧与 trampoline
handler 必须"进得去、回得来"：
1. 在**用户栈**上压一个 `sigframe`：保存完整 `pt_regs`、signum、旧 mask；
2. 把 trapframe 的 `pc` 改成 handler 地址、`sp` 改成帧底（16B 对齐）、
   `x0=signum`、`x30=返回桩`；
3. `eret` 进 handler；handler 按 AAPCS64 正常执行；
4. handler `ret` 到 **trampoline**（一小段用户代码：`mov x8,#sigreturn; svc #0`）；
5. 内核 `sigreturn` 从帧恢复全部寄存器与 mask，再 `eret` 回被中断点。
为什么返回地址要指向用户态 trampoline：handler 是用户函数，必须按用户 ABI 返回；
用 LR 把控制流交给"发 sigreturn 的桩"是最小且贴近 Linux `rt_sigframe` 的做法。
帧里存旧 mask 是为了 handler 结束后恢复屏蔽字（handler 期间通常自动屏蔽自身）。
回查：`phase9/signal.c:1`（`deliver_frame`/`sys_sigreturn`）、
`phase9/user/mini_syscall.S:1`（`__sigreturn_trampoline`）。

### 5.11.4 默认动作与可捕获性
默认动作表决定 handler 为 SIG_DFL 时的行为：终止（SEGV/ILL/FPE/INT/TERM/USR*）、
暂停（STOP）、忽略（CONT/CHLD）。可捕获性规则：
- `SIGKILL`/`SIGSTOP`：不可捕获、不可屏蔽，永远生效；
- 其余信号可装 handler、可屏蔽、可忽略。
屏蔽只是延迟，不是丢弃：信号保持 pending，解除屏蔽后在下一个递达点处理。
回查：`phase9/signal.c:1`（`default_action`/`signal_deliver`）。

### 5.11.5 fault 与信号的关系
用户态同步异常（指令/数据 abort）在真实系统中会转成信号（如 SIGSEGV/SIGBUS），
而不是简单"杀进程"：程序可以安装 handler 做清理/恢复。
实现要点：fault 分支只负责 `pending |= SIGSEGV`；
真正的终止/递达交给统一的信号路径。若恢复点仍是故障指令，会再次 fault，
因此教学实现会对 fault 递达的帧做 `pc += 4`（跳过故障指令）；
真实程序通常用 `sigsetjmp/longjmp` 或修改 ucontext 指定安全恢复点。
回查：`phase9/kernel.c:1`（`handle_exception`）。

## 5.12 虚拟内存进阶：引用计数、COW 与按需分页（通用概念）

缺页不必总是错误：它可以让内核"懒"地完成工作——fork 时先共享、写时才复制；
程序加载时先记映射、访问时才分配。本节讲通用机制与正确性要点。

### 5.12.1 struct page 与引用计数
物理内存按 4KB 页管理，每页一份元数据 `struct page { int refcount; }`，
`mem_map[]` 用"相对 RAM 基址的 pfn"索引。
**引用计数定律**：一个物理页被 N 个映射引用，refcount 就是 N。
新增映射/共享 `get_page` +1；解除映射/销毁地址空间 `put_page` -1；
只有归零才真正回到空闲链表（低层 `free_page` 应断言 refcount==0）。
为什么必须：fork 后父子共享页，若任一方退出就 free，另一方会踩到已归还页；
双重释放还会破坏空闲链表。调试时用"free/put 时报告异常 refcount"尽早暴露。
回查：`phase10/mm.h:1`、`phase10/mm.c:1`。

### 5.12.2 写时复制（COW）fork
fork 的目标是"语义复制、物理共享"：父子先映射同一批只读物理页，
并给 PTE 打一个 COW 标记（软件位）；任一方写触发缺页，内核才分配新页、
复制内容、把写者改回可写，并放下旧页的引用。
要点：
- 只对**可写页**做 COW；`.text/.rodata` 本就只读，直接共享只读即可；
- fork 时必须把父进程 PTE 也改成只读+COW（否则父写不会 fault）；
- 改完 PTE 必须刷 TLB，否则旧的可写映射还在；
- 回滚时对已 `get_page` 的页 `put_page`，页表页单独释放，避免二次 put。
COW 让 fork 的成本从"复制全部内容"降到"复制页表 + 改几个 PTE"。
回查：`phase10/proc.c:1`（`copy_user_pages`/`sys_fork`）。

### 5.12.3 PTE 软件位与地址掩码
页描述符高位有软件可用位（如 bit55），可存 COW 等标记。
**陷阱**：取物理地址时必须只取输出地址位 `[47:12]`，
不能用 `pte & ~0xFFF`——它会把 bit55 等属性带进"物理地址"，导致拷贝/释放到野地址。
同理，判断可写性看 AP 位（AArch64 AP=01 为 EL0 RW，AP=11 为 RO），
而不是简单看"是否等于某个完整 PTE 常量"。
回查：`phase10/mm.h:1`（`PTE_COW`/`PTE_ADDR`）、`phase10/mm.c:1`（`cow_break_page`）。

### 5.12.4 按需分页（demand paging）
ELF 加载时只为每个 PT_LOAD 的每个 4KB 页记录"虚拟页 → 文件偏移/长度/页内偏移"，
不分配物理页；首次取指/读写触发缺页时再 `alloc_page` + 按记录拷贝，
剩余字节保持 0（满足 .bss）。之后指令重放即可继续。
好处：程序启动更快、内存按实际访问量增长；代价：每次首访一次缺页开销。
工程要点：记录要随 exec 重建、随进程销毁；镜像必须是常驻内存（initramfs/嵌入数组）。
回查：`phase10/elf.c:1`、`phase10/mm.c:1`（`handle_page_fault`）。

### 5.12.5 缺页处理流程：先服务，再终止
用户态缺页（EC 0x20/0x21/0x24/0x25）统一进一个入口：
1. 读 ESR 判断读/写（数据 abort 的 WnR 位）与 FAR 故障地址；
2. 若 PTE 存在且是 COW 写缺页 → 私有复制（COW 服务）；
3. 若 PTE 不存在但存在 pending 记录 → 分配+填充（demand 服务）；
4. 能服务就**不推进 PC**，返回后重放指令；
5. 不能服务才交信号/终止（P6/P9 路径）。
另一个关键点：**内核写用户内存也要尊重 COW**。内核通过物理地址写会绕过 EL0 AP 位，
因此 `copy_to_user` 在写 COW 页前必须先 break，否则会写穿到共享的另一进程。
回查：`phase10/kernel.c:1`、`phase10/mm.c:1`（`copy_to_user`/`handle_page_fault`）。

## 5.13 多核（SMP）机制（通用概念）

单核的"关中断即原子"在多核失效：别的核照样并行访问共享内存。
SMP 需要：原子指令/自旋锁、次核启动、per-CPU 数据、核间中断、每核调度与负载均衡。

### 5.13.1 ldxr/stxr 与自旋锁
AArch64 的独占访问由 `ldxr`（独占读，标记监视地址）与 `stxr`（独占写）配对：
若期间没有其他核改写该地址，`stxr` 返回 0（成功）；否则返回非 0（重试）。
自旋锁 = "独占读检查 0 → 独占写 1" 的循环；失败就重试/`wfe` 等待。
正确性依赖内存屏障：
- 获取（acquire）用 `ldaxr`/`dmb ish`：锁后的读能看到锁前的写；
- 释放（release）用 `stlr`/`dmb ish` + `sev`：锁前的写先可见，并唤醒等待核。
`sevl` 在自旋前制造一次 event，避免首个 `wfe` 永久睡眠。
**关中断的分层**：纯自旋锁只解决核间互斥；若临界区可能被本核中断重入，
必须先保存 DAIF 再关中断（`irq_save` + `spin_lock`），解锁后恢复。
嵌套时内层保存的 I 位已是 1，恢复不会提前开中断。
回查：`phase11/spinlock.h:1`、`phase11/spinlock.c:1`。

### 5.13.2 次核启动：spin-table 与 PSCI
次核复位后要么在固定 mailbox 地址轮询（spin-table：主核写入口地址 + dsb，
次核看到非 0 后跳转），要么由固件/模拟器服务唤醒（PSCI：主核通过 `hvc`/`smc`
调用 CPU_ON，传目标 Aff0、入口物理地址、context）。
入口代码必须假设 MMU/缓存关闭、SP 未设置：
先用汇编按核号选每核栈并设 SP（若从 EL2 起步还需先降 EL1），
装 VBAR_EL1，设置 MAIR/TCR/TTBR/SCTLR 开 MMU，再设 CPACR/GIC CPU 接口/定时器，
最后开中断进入调度。所有步骤顺序不能乱（栈/向量未就绪就进中断 = 崩）。
**注意**：入口代码必须位于 `.text`；变量定义之后的内联汇编若没 `.section .text`
会落进 `.bss`，跳过去执行全 0 会静默失败。
回查：`phase11/smp.c:1`。

### 5.13.3 per-CPU 数据
多核下 `current`、就绪队列、定时器、GIC CPU 接口、PPI 使能位都是 **per-CPU**。
两种实现：数组按 CPU 号索引（`percpu_current[mpidr & 0xFF]`，教学直观），
或 `TPIDR_EL1` 保存 per-cpu 基址 + 固定偏移（Linux 做法，访问更快）。
`current` 可以做成宏展开成"本核 current"，避免各函数到处传核号；
汇编路径则调用一个 `smp_current()` 函数取本核任务。
数据结构里凡是被多核共享的，必须用锁/原子保护；凡是被某个核独占的（per-cpu），
不需要锁。
回查：`phase11/proc.h:1`、`phase11/proc.c:1`。

### 5.13.4 SGI/IPI 核间中断
GIC 的 SGI（Software Generated Interrupt，0-15）用于核间通信：
发送方写 `GICD_SGIR`（SGI 号 + 目标 CPU 位图 + TargetListFilter），
接收方在 IRQ 里用 `IAR & 0xF` 识别 SGI 号。
典型用途：重调度（让目标核立刻跑 scheduler）、唤醒 wfe 核、TLB shootdown。
GICv2 的 `GICC_*` 与 PPI `ISENABLER0` 是 banked 的：每个核都要初始化自己的副本。
EOIR 要在 `schedule()` **之前**写，否则切走后中断未被确认。
回查：`phase11/gic.c:1`、`phase11/irq.c:1`。

### 5.13.5 每核就绪队列与负载均衡
每核一份 runqueue（+ 自己的锁），`schedule()` 只从本核队列取任务；
任务运行时不在队列里，被抢占时放回本核队列。
负载均衡的最简形式：本核队列空时，去其他核队列"偷"一个；更复杂的有周期性
迁移/负载指标/亲和性。
多核调度必须保证同一任务不会被两个核同时运行：出队 + `RUNNABLE→RUNNING`
的状态转换要在锁内原子完成。
锁序（如 sched→rq→mm/heap/print）要在项目里统一并写进文档，否则容易死锁。
回查：`phase11/proc.c:1`（`schedule`/`steal_locked`/`sched_enqueue`）。

# 第 6 章 QEMU

## 6.1 常用命令
```bash
qemu-system-aarch64 -M virt -cpu cortex-a53 -nographic -kernel kernel.bin
```
| 选项 | 含义 | 本项目为什么 |
|---|---|---|
| `-M virt` | ARM64 虚拟开发板 | 内存 0x40000000 起 128MB；GIC/UART 固定地址 |
| `-cpu cortex-a53` | 指定 CPU 型号 | 强制 AArch64，避免默认版本差异 |
| `-nographic` | 串口重定向到终端 | kprintf 输出直接可见；退出 `Ctrl-A x` |
| `-kernel` | 加载裸二进制到 0x40080000 并执行 | 与 phase5/linker.ld 基址一致 |
| `-S -s` | 启动即挂起 + 开 gdb 端口 1234 | 调试 |

## 6.2 virt 平台硬件地址
| 设备 | 基址 | 中断 | 说明 |
|---|---|---|---|
| RAM | `0x40000000` | — | 128MB；内核 `0x40080000`；DTB 由固件放在 RAM 某处 |
| UART0 (PL011) | `0x09000000` | SPI 33 | `DR@0`、`FR@0x18` |
| GICD | `0x08000000` | — | Distributor |
| GICC | `0x08010000` | — | CPU Interface |
| 定时器 | — | PPI 27（虚拟）| 62.5MHz |

## 6.3 UART/PL011 串口详解（`phase1/uart.c`）
QEMU virt 的串口是 ARM PrimeCell **PL011**，MMIO 基址 `0x09000000`。
**为什么输出就靠它**：ARM 没有 x86 的 VGA 文本模式；QEMU 把 PL011 串口重定向到终端
（`-nographic`），所以 `uart_putchar` 就是内核唯一的"显示器"。

关键寄存器（32 位 MMIO）：
| 偏移 | 寄存器 | 关键位 | 用途 |
|---|---|---|---|
| `0x00` | DR（Data Register，数据寄存器） | bit[7:0]=数据 | 读=收字符，写=发字符 |
| `0x18` | FR（Flag Register，标志寄存器） | bit5 `TXFF`、bit4 `RXFE`、bit3 `BUSY` | 标志：发送 FIFO 满 / 接收 FIFO 空 / 正在发送 |
| `0x24/0x28` | IBRD/FBRD | 波特率整数/小数 | 教学轮询不配置（QEMU 固件已设默认） |
| `0x2C` | LCR_H | 字长/校验/停止位 | 教学不配置 |
| `0x30` | CR | bit0 `UARTEN` 等 | 串口使能；QEMU 固件已开 |

**发送流程（轮询）**：`while (FR & (1<<5));` 等 `TXFF=0`（发送 FIFO 有空位）→ `DR = c`。
**为什么等"有空位"而不是等"发完"**：PL011 有 16 字节发送 FIFO（First-In First-Out，先进先出队列），写进去就排队异步发送；
等"有空位"即可连续写（吞吐高），不必等每个字符物理发完（慢）。只有要确保"全部发完"
（如关电源前）才查 `BUSY`。

**为什么 DR/FR 必须 volatile**：见 4.2——编译器不知道这些地址是硬件寄存器，不加 volatile
可能把"写 DR"优化掉，或把"读 FR"缓存成一次。**MMIO 永远 volatile**。

**换行陷阱**：许多终端把 `\n` 当"换行但光标不归位"，串口规范要 **`\r\n`**（回车+换行）。
本项目 `kprintf` 把格式串逐字符直发（`phase1/kprintf.c`），`\n` 原样输出——QEMU 的
串口终端通常显示正常；若在严格终端出现"阶梯式"错位，就要在 `\n` 前补发 `\r`。

**为什么 DR 是 32 位却只写低 8 位**：DR 是 32 位映射，但数据只在 bit[7:0]，
高位忽略。**读回 DR 是"接收"而不是"回读刚写的"**——MMIO 读 DR 从接收 FIFO 取数。

**收/发分离**：DR 读写是两条通道（读=RX、写=TX）。教学内核只发不收；
接收要判 `RXFE` 再读，配合中断可做输入（后续 phase 可扩展）。

**为什么发送用轮询而不是中断**：输出是低频操作；等 TXFF 清空通常在几个周期内完成，
轮询简单且正确。中断发送适合高频吞吐，是进阶优化。

## 6.4 运行验证
- 启动即打印 `Hello GeOS Phase N!`；
- 各阶段预期输出见 8.5 验证清单；
- 无输出/卡死的排查：加 `-d in_asm` 看反汇编，或 `-d int` 看中断，或 GDB 单步。

## 6.5 QEMU 与真实硬件的差别
1. **启动 EL 不同**：QEMU 可 EL1 或 EL2 启动，`phase5/boot.S` 兼容两种。
2. **内存内容**：QEMU 冷启动 RAM 可能非零，所以 BSS 显式清零。
3. **DTB**：QEMU 传的设备树在 RAM 中，且会被后续分配覆盖 → 必须先 `dtb_relocate`。
4. **GIC 版本**：virt 用 GICv2（GICC/GICD MMIO），真实 SoC 常是 GICv3（系统寄存器）。
5. **定时器**：QEMU 虚拟定时器行为稳定，真实硬件各有差异。

## 6.6 常见细小知识点与坑
- **`char` 的符号性**：AArch64（AAPCS64）下 `char` **默认无符号**（0-255），与 x86 默认
  有符号不同。`char c = 0xFF; if (c < 0)` 在 ARM 上恒假。要负数就显式 `signed char`。
- **空循环延时会被优化掉**：`for (int i=0; i<1000000; i++);` 在 `-O2` 下被删除（循环无副作用）。
  延时必须碰 volatile：`for (volatile int i=0; i<1000000; i++);` 或读 volatile 变量。
- **忙等标志必须 volatile**：`while (reg & BIT)` 里 `reg` 必须是 `volatile unsigned int *`，
  否则编译器可能"读一次即死循环"或直接跳过（见 4.2）。
- **位运算优先级**：`&` 优先级低于 `==`/`&&`。`if (x & 3 == 3)` 实际是 `x & (3==3)`！
  正确写法 `(x & 3) == 3`；判位建议 `(x >> n) & 1`。
- **移位越宽 / 负数位移是 UB**：`1 << 32`（对 32 位 int）是未定义行为，用 `1UL << 32`。
- **LDR 立即数偏移有范围**：`ldr x0,[sp,#imm]` 的立即数按访问宽度缩放且范围有限，
  超出会汇编报错——拆成两步（`add` + `ldr`）。
- **`kernel_main` 不能"返回"**：裸机没有 OS 回收它；函数末尾要 `for(;;)` 或跳 `hang`，
  否则"掉出函数末尾"是 UB（PC 变随机值）。
- **字符串必须 `\0` 结尾**：`char buf[8]` 拷入 8 个字符就丢 `\0`，`uart_puts` 会越界读到
  任意内存直到碰上 0。
- **结构体对齐 vs packed**：编译器按成员插入 padding 对齐；与硬件格式（ELF 头、寄存器表）
  交互必须 `packed`，否则字段错位（见 4.3）。
- **`-nographic` 下 QEMU 操作**：`Ctrl-A x` 退出、`Ctrl-A c` 进 monitor（`info registers`
  看寄存器、`xp` 读物理内存）。
- **改了链接基址要同步 QEMU**：`-kernel` 把镜像载到 `0x40080000`，与 `phase5/linker.ld`
  一致；改基址必须两边同步（本项目固定）。

# 第 7 章 编译与链接

## 7.1 工具链流程
```
user_exec.S ─as─→ user_exec.o ─(gcc -Ttext)─→ user_exec.elf ─objcopy─→ user_exec.bin
boot.S ─as─→ boot.o ┐
vectors.S ─as─→ vectors.o │
sched.S ─as─→ sched.o ├─(gcc -T linker.ld，各 phase 一份)─→ kernel.elf ─objcopy─→ kernel.bin
*.c ─gcc -c─→ *.o ─────┘
```
- `as` 汇编器：`.S`（需预处理的汇编）→ `.o`（可重定位目标文件）。
- `gcc -c` 编译器：`.c` → `.o`。
- `gcc -T` 链接器：`.o` 们 → 可执行 ELF（分配地址、解析符号、合并节）。
- `objcopy -O binary`：剥掉 ELF 头 → 裸字节（`.bin`）。

## 7.2 编译选项详解（`phase5/Makefile:8-9`）
| 选项 | 含义 | 为什么 |
|---|---|---|
| `-std=gnu99` | C99 + GNU 扩展 | `for(int i..)` 等 |
| `-ffreestanding` | 不链接 libc，不假设 main | 裸机无标准库 |
| `-O2` | 优化 | 性能；但必须配 -mgeneral-regs-only |
| `-Wall -Wextra` | 警告全开 | 抓错 |
| `-mgeneral-regs-only` | **禁止浮点/NEON 寄存器** | EL1 未开 FP，NEON 指令触发 Unknown EC 异常 |
| `-nostdlib` | 不链接标准启动/库 | 自定义入口 |
| `-lgcc` | 链接编译器运行时 | 提供除法等 |

**`-mgeneral-regs-only` 为什么必须**：编译器在优化时可能生成 NEON（`v0-v31`）指令，
比如把清页表循环向量化（`phase5/mm.c:68` 注释）。EL1 默认未启用 FP/SIMD（Single Instruction, Multiple Data，单指令多数据），
一执行 `fmov`/`dup` 等就触发 `ESR.EC=0x00 Unknown` 异常（phase1 曾踩坑）。
这个选项让编译器只敢用通用寄存器。

## 7.3 链接脚本（`phase5/linker.ld`）
```ld
ENTRY(_start)           ; 入口符号
. = 0x40080000;         ; 位置计数器 = 链接基址（必须 = QEMU 加载地址）
SECTIONS {
  .text : { *(.text.boot) *(.text) }   ; .text.boot 最前（QEMU 从首字节执行）
  .rodata : { *(.rodata) }
  .data   : { *(.data) }
  .bss : {
    . = ALIGN(16);                      ; 栈 16 字节对齐（AAPCS 要求）
    __bss_start = .;                    ; 变量在前
    *(COMMON) *(.bss)
    stack_bottom = .;                   ; 栈在后（向下生长）
    . = . + 0x10000;                    ; 预留 64KB
    stack_top = .;
    __bss_end = .;                      ; 空闲内存从此开始
  }
}
```
**为什么变量在前、栈在后**：栈向下生长，若栈放前面、变量在后面，
栈溢出会静默覆盖代码/变量（难查）；放后面则溢出撞变量区（可观察/可保护）。

**链接脚本暴露给 C/汇编的符号**：`__bss_start`、`__bss_end`、`stack_top` 是链接器符号，
在汇编里 `ldr x0,=__bss_start`（`phase5/boot.S:52-53`）取它们的**地址**。
C 里用 `extern char __bss_end[]; (unsigned long)__bss_end`（`phase5/mm.c:5`）。

## 7.4 重定位与符号（链接原理）
- 每个 `.o` 有自己的节和"未解析符号"（如 `uart_putchar`、`kernel_main`）。
- 链接器把所有 `.text` 合并、分配最终地址、回填所有引用（重定位）。
- 绝对寻址（`ldr x0,=sym`）回填 64 位地址；PC 相对（`bl`/`adr`）回填差值。
- **链接地址 = 加载地址**（本项目 identity）：所以基址错 = 全部绝对寻址错 = 跑飞。
- 工具：`nm`（符号表）、`objdump -d`（反汇编，看重定位是否回填正确）。

## 7.5 各阶段 Makefile 递增关系
| 阶段 | 新增源文件 | 说明 |
|---|---|---|
| basics | boot.S kernel.c | 最小启动 + 打印 |
| phase0 | + vectors.S | 异常向量 + decode_ec |
| phase1 | + uart kprintf dtb mm heap | 串口/格式化/DTB/MMU/堆 |
| phase2 | + gic timer irq pt_regs | 中断 + 定时器 |
| phase3 | + proc sched | 线程 + 调度 |
| phase4 | + syscall | EL0 用户程序 + 系统调用 |
| phase5 | + elf user_elf | 进程 fork/exec/wait |

## 7.6 常见链接错误
| 报错 | 原因 | 修复 |
|---|---|---|
| `undefined reference to 'kernel_main'` | 符号未定义/未链接 | 检查拼写、是否加入 OBJS |
| `multiple definition` | 重复定义 | 检查是否 `#include` 了 .c 而非 .h |
| 链接后跑飞 | 基址/入口/布局错 | 核对 phase5/linker.ld 基址、`.text.boot` 顺序 |
| 绝对地址错乱 | 加载地址 ≠ 链接地址 | 保持 0x40080000 |
| 栈溢出静默 | 栈未对齐/太小 | `ALIGN(16)`、调大 0x10000 |

# 第 8 章 调试与故障排查

## 8.1 反汇编与符号
```bash
aarch64-elf-objdump -d kernel.elf          # 全部反汇编
aarch64-elf-objdump -d -j .text kernel.elf # 只看某节
aarch64-elf-nm kernel.elf                  # 符号表（查 __bss_start 等地址）
aarch64-elf-readelf -h/-l/-S kernel.elf    # ELF 头/程序头/节头
aarch64-elf-size kernel.elf                # 各节大小
```
**用途**：核对 `SAVE_EL1` 的 stp 偏移、`cpu_switch_to` 布局、`ldr x0,=__bss_start`
是否编译成正确地址。

## 8.2 GDB + QEMU 联调
```bash
# 终端 1：
qemu-system-aarch64 -M virt -cpu cortex-a53 -nographic -kernel kernel.bin -S -s
# 终端 2：
aarch64-elf-gdb kernel.elf
(gdb) target remote :1234
(gdb) break kernel_main
(gdb) continue
(gdb) info registers
(gdb) x/16gx $sp          # 看 pt_regs 现场
(gdb) x/i $pc
(gdb) layout asm          # TUI
(gdb) watch *0x40080000   # 硬件断点/观察点
```
注意：`-S` 挂起在 EL2 最早处，gdb 连上后可 `set $pc=0x40080000` 直接跳到内核入口，
或用 `x/20i $pc` 确认启动汇编。

## 8.3 QEMU monitor（`Ctrl-A c` 后）
```text
(qemu) info registers     # 查看 CPU 寄存器
(qemu) info mtree         # 内存设备树（各外设地址）
(qemu) xp/4xw 0x09000000  # 物理内存读（不受 MMU 影响）
(qemu) quit
```

## 8.4 常见故障 → 诊断表
| 现象 | 典型原因 | 排查/修复 |
|---|---|---|
| `Unknown EC=0x00` | EL1 未开 FP，NEON/浮点指令 | 编译加 `-mgeneral-regs-only`；清页表循环易被向量化 |
| Data Abort EC=0x24/0x25 | 访问未映射地址/权限不足 | 看 `FAR_EL1`；查页表是否建、AP 对不对；`tlbi` 是否刷 |
| 一开 MMU 就挂 | 页表未 4K 对齐/描述符位错/没 identity | `nm` 查 `pg_l0` 对齐；对照 `phase5/mm.c` 9 步 |
| 跑飞（PC 乱） | 链接基址错/栈不对齐/LR 被覆盖 | 基址 0x40080000；`ALIGN(16)`；看栈是否越界 |
| 定时器不触发 | DAIF.I 没开/ISENABLER 没使能/漏 EOIR | `daifclr`（`phase5/sched.S`）；`phase2/gic.c`；`phase5/irq.c` 末尾 EOIR |
| Tick 跳秒 | 没重载 `cntv_tval_el0` | `timer_reload` 在 IRQ 里 |
| 系统调用返回错 | 返回值没写回 `regs->x[0]` | `phase5/syscall.c:51` |
| fork/exec 后崩 | 页表复制不全/没刷 TLB/栈页被释放 | `sys_fork` copied；`sys_exec` tlbi；`free_user_pgdir` |
| 打印乱码 | UART 忙等漏/换行 | `uart_putchar` TXFF 判断 |
| 死循环 | wfe/wfi 或 `while(1)` 停在已知点 | GDB 看 PC 在哪 |

## 8.5 每阶段验证清单
| 阶段 | 预期输出 |
|---|---|
| basics/phase0/phase1 | `Phase N done`（或等价打印） |
| phase2 | 周期 `Tick` |
| phase3 | `[IDLE][T1][T2]` 轮转 |
| phase4 | `[U1 pid=1][U2 pid=2]` 用户程序输出 |
| phase5 | `[Init] Hello, PID 1` → `before exec` → `Hello from exec!` → `[Init] reaped child` |

# 第 9 章 阅读路线与速查索引

按顺序读：`basics` → `phase0` → `phase1` → `phase2` → `phase3` → `phase4` → `phase5` → `phase6` → `phase7` → `phase8` → `phase9` → `phase10` → `phase11`。
每阶段先读对应 `phaseN.md`（有差异表与运行命令），代码注释逐行读，遇到不懂的词条回本文档。

| 想搞懂 | 看这里 |
|---|---|
| ARM64 寄存器/ABI | 1.1 |
| 系统寄存器位布局 | 1.2 |
| 异常/向量/现场保存 | 1.3 |
| MMU/页表 | 1.4 + `phase1/mm.c`、`phase5/mm.c` |
| 指令集/寻址/屏障 | 1.5 |
| ELF 结构与加载 | 第 2 章 + `phase5/elf.c` |
| 设备树 DTB | 第 3 章 + `phase1/dtb.c` |
| volatile/属性/内联汇编/位运算 | 第 4 章 |
| 启动流程 | 5.1 + `phase5/boot.S` |
| 中断/GIC | 5.2 + `phase2/gic.c`、`phase5/irq.c` |
| 上下文切换/调度 | 5.3 + `phase5/sched.S`、`phase5/proc.c` |
| 进程/fork/exec/wait | 5.4 + `phase5/proc.c` |
| 系统调用 ABI | 5.5 + `phase5/syscall.c`、`phase5/kernel.c` |
| 用户态地基（异常隔离/初始栈 ABI/execve 传参/FPU/brk/copy_from_user/负 errno） | 5.8 + `phase6` 各文件 |
| 用户侧 C 库（crt0/errno 契约/printf/空闲链表 malloc/string/静态库嵌入） | 5.9 + `phase7/user` 各文件 |
| 文件系统（fd 与 file 对象/VFS ops/cpio newc/exec-by-path/fstat 与 isatty） | 5.10 + `phase8` 各文件 |
| 信号（pending/mask/handler/递达点/信号帧与 trampoline/默认动作/fault→信号） | 5.11 + `phase9` 各文件 |
| 虚拟内存进阶（struct page 引用计数/COW fork/PTE 软件位/demand paging/缺页服务） | 5.12 + `phase10` 各文件 |
| 多核（ldxr/stxr 与自旋锁/次核启动/per-CPU/SGI-IPI/每核 rq 与偷任务/屏障） | 5.13 + `phase11` 各文件 |
| 关中断同步 | 5.6 |
| QEMU 平台 | 第 6 章 |
| 编译链接 | 第 7 章 + `phase5/Makefile`、`phase5/linker.ld` |
| 调试与故障排查 | 第 8 章 |
| 串口/打印/堆 | `phase1/uart.c`、`phase1/kprintf.c`、`phase1/heap.c` |
| 运行验证 | 各 `phaseN.md` + 8.5 |








