# GeOS 知识参考书（阅读本项目的必备知识）

> 本文档是阅读 GeOS 各阶段源码（`basics/`、`phase0/`~`phase5/`）时对照查询的参考书，
> 覆盖：ARM64 架构（寄存器/指令/异常/MMU）、ELF、设备树、裸机 C 惯用法、操作系统原理、QEMU、编译与链接、调试。
> 每个词条都尽量讲到**原理层**（为什么这么做、硬件背后做了什么），并标注项目 `file:line` 便于回查。
> 建议按 `basics` → `phase0` → … → `phase5` 顺序阅读源码，同时用本文档查词条。

---

# 第 1 章 ARM64（AArch64）基础知识

## 1.1 通用寄存器与调用约定

### 1.1.1 寄存器概览
AArch64 提供 **31 个 64 位通用寄存器 `x0`~`x30`**，加若干专用寄存器：

| 寄存器 | 64 位 | 32 位 | 角色（AAPCS64） | 说明 |
|---|---|---|---|---|
| 参数/返回 | `x0`~`x7` | `w0`~`w7` | 函数参数 1-8 + 返回值 | **caller-saved** |
| 临时 | `x9`~`x15` | `w9`~`w15` | 编译器临时 | caller-saved |
| IP0/IP1 | `x16`~`x17` | — | 内部过程调用/PLT 跳板 | 被调方可不保存 |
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
- 栈向下增长，**`sp` 必须 16 字节对齐**（任何时刻）；这是 `linker.ld` 里 `ALIGN(16)` 的原因。

**推论**：上下文切换（`cpu_switch_to`）发生在"两个函数之间"，此时 x0-x18 的值
调用方本就不指望跨函数存活，所以只需保存 callee-saved：x19-x28 + fp + sp + lr = 12 个 64 位。
多保存反而是浪费；少保存则被切换的线程回来时寄存器被破坏。

### 1.1.3 汇编调用 C 的参数实例（`boot.S:72-73`）
```asm
mov  x0, x20        ; 之前保存的 DTB 地址放入 x0 —— 这就是 kernel_main 的第一个参数
bl   kernel_main    ; 调用 C 函数
```
C 端 `void kernel_main(unsigned long dtb)` 拿到的 `dtb` 就是 x0 的值。

## 1.2 PSTATE 与系统寄存器

### 1.2.1 PSTATE（处理器状态）
`PSTATE` 是逻辑上的处理器状态视图（不是物理寄存器），由 `SPSR_<EL>` 保存/恢复：

| 位 | 名称 | 含义 |
|---|---|---|
| `[31:28]` | N/Z/C/V | 条件标志：负数/零/进位/溢出（`cmp` 等运算设置） |
| `[9]` | D | Debug mask |
| `[8]` | A | SError mask（异步错误屏蔽） |
| `[7]` | I | **IRQ 屏蔽位**——本项目开关中断就是动这一位 |
| `[6]` | F | FIQ 屏蔽位 |
| `[5]` | M[4] | 保留 |
| `[4]` | M[3] | 0=AArch64 状态 |
| `[3:2]` | M[1:0] | **EL 号**：`00`=EL0，`01`=EL1，`10`=EL2，`11`=EL3 |
| `[1:0]` | M[1:0]（若在 EL0 重读） | SP 选择：`0`=SP_EL0，`1`=SP_<current>（EL1h/EL2h） |

**读取当前 EL**：`mrs x0, CurrentEL`，`EL[3:2]` 编码为 0x4=EL1、0x8=EL2、0xC=EL3。
`boot.S:25-27` 就是 `cmp x0,#0x8; b.eq drop_to_el1`。

**屏蔽/解屏蔽中断**（`irq.c:13-18`）：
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

### 1.2.3 项目用到的系统寄存器（含位布局）
**启动/降级（`boot.S`）**
| 寄存器 | 关键位 | 本项目值 | 作用 |
|---|---|---|---|
| `HCR_EL2` | bit31 `RW` | `1<<31` | EL1 使用 AArch64（0 则 AArch32） |
| `CNTHCTL_EL2` | bit3 `EL1VCTEN`、bit4 `EL1VCEN` | `0x18` | 放行 EL1 读虚拟计数/写虚拟定时器，否则 trap 到 EL2 |
| `CNTVOFF_EL2` | 64 位虚拟偏移 | `0` | CNTVCT = CNTPCT - 偏移 |
| `ELR_EL2` | 64 位 | `el1_setup` 地址 | `eret` 后 PC 跳到这里 |
| `SPSR_EL2` | M 字段 | `0x5` | 返回状态 = EL1h（M=0101：AArch64、EL1、用 SP_EL1），且不屏蔽 DAIF |

**内存/MMU（`phase1/5 mm.c`）**
| 寄存器 | 关键位 | 本项目值 | 作用 |
|---|---|---|---|
| `MAIR_EL1` | 8×8 位属性 | `0x04FF` | 见 1.4.3 |
| `TCR_EL1` | 见 1.4.4 | 见 1.4.4 | 翻译配置 |
| `TTBR0_EL1` | BADDR | `pg_l0` | EL0/低半地址空间基表 |
| `TTBR1_EL1` | BADDR | `pg_l0`（phase1-4）；phase5 内核表 | 高半地址空间基表 |
| `SCTLR_EL1` | bit0 M、bit2 C、bit12 I | `0x5` 或加缓存 | 开 MMU/数据缓存/指令缓存 |
| `VBAR_EL1` | 2KB 对齐 | `exception_vectors` | 异常向量表基址 |

**异常现场（`vectors.S`、`kernel.c`）**
| 寄存器 | 含义 | 项目读取 |
|---|---|---|
| `ELR_EL1` | 异常发生时被中断指令的 PC | SAVE 存进 pt_regs.pc；RESTORE 写回后 `eret` |
| `SPSR_EL1` | 异常发生时 PSTATE 的快照 | SAVE 存进 pt_regs.pstate |
| `ESR_EL1` | 异常综合寄存器：`[31:26]`=EC、`[25]`=IL、`[24:0]`=ISS | `(esr>>26)&0x3F` 判 SVC |
| `FAR_EL1` | 故障地址（abort 类异常） | 打印调试 |
| `SP_EL0/SP_EL1` | 两级栈指针 | SAVE_EL0 读 `sp_el0` 存用户栈 |

**定时器（`timer.c`）**
| 寄存器 | 含义 |
|---|---|
| `CNTFRQ_EL0` | 计数器频率（QEMU 62.5MHz） |
| `CNTV_TVAL_EL0` | 虚拟定时器倒数计数（每周期减 1，到 0 触发中断） |
| `CNTV_CTL_EL0` | bit0 使能；bit1 IMASK（屏蔽中断）；bit2 ISTATUS（只读，是否触发） |

## 1.3 异常与向量表

### 1.3.1 异常级别（EL）与为什么要分级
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
这就是 `vectors.S` 里 `SAVE_EL1/SAVE_EL0` 存在的原因。若漏存任何寄存器，
C 处理函数一执行就会破坏被中断程序的现场。

### 1.3.3 向量表：16 个槽位
`VBAR_EL1` 指向 **2KB 对齐**的表，16 槽 × 128 字节：

| 偏移 | 异常来源 | 典型事件 | 本项目 |
|---|---|---|---|
| `0x000` | EL1 同步 + SP_EL1 | SVC、abort、undef（内核里） | `common_sync_el1` |
| `0x080` | EL1 IRQ + SP_EL1 | 定时器（内核态被打断） | `common_irq_el1` |
| `0x100` | EL1 FIQ + SP_EL1 | 快中断 | 不用 |
| `0x180` | EL1 SError + SP_EL1 | 异步错误 | 不用 |
| `0x200` | EL0 同步 + SP_EL0 | EL0 用 SP_EL0 时 | 本项目 EL0 全用 SP_EL1 |
| `0x280` | EL0 IRQ + SP_EL0 | | |
| `0x300` | EL0 FIQ + SP_EL0 | | |
| `0x380` | EL0 SError + SP_EL0 | | |
| `0x400` | EL0 同步 + SP_EL1 | **`svc #0` 系统调用** | `common_sync_el0` → `handle_syscall` |
| `0x480` | EL0 IRQ + SP_EL1 | 用户程序被打断 | `common_irq_el0` |
| `0x500` | EL0 FIQ + SP_EL1 | | |
| `0x580` | EL0 SError + SP_EL1 | | |
| `0x600`-`0x780` | EL0 AArch32 四种 | 32 位兼容 | 不用 |

**SP 选择规则**：异常进入后使用哪个 SP，由 `SPSR` 中"被中断方的 M 字段"决定——
M=EL1h 用 SP_EL1，M=EL0t 用 SP_EL0。QEMU 下 EL0 通常配 SP_EL1（见 `boot.S` 的 SPSR=0x5），
所以本项目 0x400/0x480 槽用 SP_EL1 栈。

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

### 1.3.5 现场保存：pt_regs 与 272 字节布局
异常处理必须保存全部现场才能安全调用 C 并返回。`pt_regs.h`：

```c
struct pt_regs {
    unsigned long x[31];   /* x0..x30，共 248 字节 */
    unsigned long sp;      /* @248 */
    unsigned long pc;      /* @256 = ELR_EL1 */
    unsigned long pstate;  /* @264 = SPSR_EL1 */
};                         /* sizeof = 272 */
```
`SAVE_EL1`（`phase5/vectors.S:7-30`）逐条 `stp x_i,x_{i+1},[sp,#off]` 填入。
偏移表：`x0`@0 … `x30`@240，`sp`@248，`pc`@256，`pstate`@264。
**这 272 字节的偏移必须与汇编完全一致**——C 代码 `regs->x[8]` 就是 `[sp+64]`。

**`sp` 字段怎么来的（EL1 与 EL0 不同）**：
- EL1 陷入：当前 `sp` 就是被中断时的内核栈指针，`add x1,sp,#272` 回算原值存入（`vectors.S:25-26`）。
- EL0 陷入：用户栈指针在 **`sp_el0`**（EL0 用的是独立栈），直接 `mrs x1, sp_el0` 读（`vectors.S:52-53`）。
`RESTORE_EL0` 里要 `msr sp_el0,x1` 写回（`vectors.S:105-106`），否则用户程序栈指针丢失。

## 1.4 内存管理单元（MMU）与 4 级页表

### 1.4.1 虚拟地址布局与翻译级别
AArch64 默认 48 位虚拟地址（本项目 `TCR.T0SZ=16` → 64-16=48 位）。

```
63            48  47            39  38            30  29            21  20            12  11     0
+---------------++---------------+---------------+---------------+----------------+----------+
| 符号扩展 (T1SZ/T0SZ) |   L0 索引     |   L1 索引     |   L2 索引     |    L3 索引      |  页内偏移  |
|   （高半 T1SZ 用 TTBR1，低半 T0SZ 用 TTBR0）   |   9 位        |   9 位        |    9 位         |  12 位     |
```

| 级别 | vaddr 位 | 索引宽 | 每项覆盖 | 256 项时覆盖 | 本项目 |
|---|---|---|---|---|---|
| L0 | [47:39] | 9 | 512GB | 128TB | `pg_l0`，只用 [0] |
| L1 | [38:30] | 9 | 1GB | 512GB | 设备/内存分界 |
| L2 | [29:21] | 9 | 2MB | 1GB | 内核 2MB 块 / 指向 L3 |
| L3 | [20:12] | 9 | 4KB | 2MB | 用户 4KB 页 |

**索引计算**：`idx_L2 = (va >> 21) & 0x1FF`、`idx_L3 = (va >> 12) & 0x1FF`
（`map_page`，`mm.c:169-171`）。

### 1.4.2 描述符与位域
**表描述符（低 2 位 = 11）**：`[47:0]=下一级表基址`（4KB 对齐）+ `[63:1]` 标志。
**块/页描述符（低 2 位 = 01 或 11）**：

| 位 | 名称 | 含义 |
|---|---|---|
| [0] | Valid | 1=有效 |
| [1] | Table/Block | 1=页（L3），0=块（L1/L2） |
| [2:4] | AttrIndx | **MAIR 属性索引**（0=Normal，1=Device，本项目） |
| [5] | NS | 非安全 |
| [6:7] | AP | 权限：00=EL1 读写，01=EL1 读+EL0 读写，10=EL1 只读，11=EL1/EL0 只读 |
| [8:9] | SH | 共享：00=非共享，01=保留，10=Outer，11=Inner |
| [10] | AF | 访问位（Access Flag），必须置 1 |
| [11] | nG | 非全局（TLB 用 ASID 区分） |
| [12+] | PXN/UXN | 禁止执行（内核/用户各一） |
| [47:12] | 物理地址 | 物理页/块基址 |

**项目中的具体值**：
```c
#define ATTR_AF (1UL<<10)
#define ATTR_SH_INNER (3UL<<8)
#define ATTR_AP_RW_EL1 (0UL<<6)
#define ATTR_AP_RW_EL0 (1UL<<6)     /* mm.c:54-59 */
```
内核块：`paddr | AF | SH | AP_EL1 | (0<<2) | 0x1`（块）。
用户页：`paddr | AF | SH | AP_EL0 | (0<<2) | 0x3`（页）。

### 1.4.3 MAIR：内存属性
`MAIR_EL1` 由 8 个 8 位属性字段组成（Attr0 在最低位字节）。每个 8 位编码：
- **Device**：`00`=Device-nGnRnE（不合并、不重排、不强缓存、不重复读）
- **Normal**：`Wb` 组合，如 `0xFF`=Normal Write-Back Read-Allocate Write-Allocate。

本项目 `MAIR=0x04FF`：Attr0=0xFF（Normal WBWA），Attr1=0x04（Device nGnRnE）。
这就是**串口/GIC（Device）不可缓存、RAM（Normal）可缓存**的根源——
Device 属性保证 MMIO 写不被合并、读不被缓存，这对硬件寄存器至关重要。

### 1.4.4 TCR 位域（本项目 tcr 值逐位拆解，`mm.c:98-103`）
```
TCR_EL1 位域：
[5:0]  T0SZ = 16        → 低半地址空间 64-16 = 48 位
[7:6]  TG0  = 0         → 4KB 粒度
[9:8]  IRGN0 = 1        → Inner Write-Back
[11:10] ORGN0 = 1       → Outer Write-Back
[13:12] SH0 = 3         → Inner Shareable
[21:16] T1SZ = 16       → 高半地址空间 48 位
[23:22] TG1 = 2         → 4KB 粒度（TTBR1 用的编码不同）
[25:24] IRGN1 = 1
[27:26] ORGN1 = 1
[29:28] SH1 = 3
[33:32] IPS = 2         → 40 位物理地址
[37]    AS = 0          → ASID 8 位
[42:37] 其他（EPD 等）= 0
```
本项目 tcr 变量拼接：`(16<<0)|(16<<16)|(0<<14)|(2<<30)|(3<<12)|(3<<28)|(1<<8)|(1<<24)|(1<<10)|(1<<26)|(2<<32)`。
其中 `3<<12`=SH0、`3<<28`=SH1、`1<<8`/`1<<24`=IRGN、`1<<10`/`1<<26`=ORGN、`2<<32`=IPS。

### 1.4.5 打开 MMU 的 9 步（`mm.c mmu_init`）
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
  本项目 phase1-4 双表同指 pg_l0（单地址空间，`mm.c:106-109` 注释已说明）；phase5 用 TTBR0 做进程切换。
- **`tlbi vmalle1`**：VA 翻译缓存（TLB）在页表改后可能残留旧映射，必须全刷。
  `dsb sy` 等屏障保证刷新完成（`isb` 让后续取指用新映射）。

## 1.5 指令集速查（含寻址模式与语义）

### 1.5.1 寻址模式
| 模式 | 形式 | 语义 | 项目 |
|---|---|---|---|
| 立即数 | `mov x0,#0x18` | 立即数（AArch64 立即数有编码范围，汇编器可展开 movz/movk/movn） | `boot.S:38` |
| 寄存器 | `mov x0,x20` | 直接传 | `boot.S:10` |
| PC 相对 | `adr x1,msg` | PC 加减 ±1MB；`adrp` ±4GB（页粒度） | `user_exec.S:9` |
| 基址+偏移 | `ldr x0,[sp,#16]` | 无符号立即数偏移（4KB 内，按访问宽度缩放） | `vectors.S` 全篇 |
| 前索引 | `stp x29,x30,[sp,#-16]!` | 先减/加偏移，再访问（! 表示更新基址） | 编译器 prologue |
| 后索引 | `str x2,[x0],#8` | 先访问，再基址+=偏移 | `boot.S:57` |

### 1.5.2 数据传送
- `ldr/stp`、`ldp/stp`：加载/成对加载。`stp` 一次写 16 字节，**要求地址 16 字节对齐**
  （`SAVE_EL1` 里 `[sp,#0],[sp,#16]…` 都是 16 对齐的）。
- `ldr x0,=sym`：伪指令，汇编器在 literal pool（常量池）存 64 位地址，
  实际变成 `ldr x0,pool; ... pool: .quad sym`。加载位置与代码基址相关。
- `adr`/`adrp`：真·PC 相对，**位置无关**（PIC）——`user_exec.S` 的 `adr x1,msg`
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
`boot.S` 的 `b.eq`/`b.hs`（hs=无符号高于等于）就是例子。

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
是标准三连（`mm.c:112`、`proc.c:256-260`）。

### 1.5.6 汇编器常用伪指令
| 伪指令 | 作用 | 项目 |
|---|---|---|
| `.section .text.boot` | 放入指定段 | `boot.S:5`（保证排最前） |
| `.global _start` | 导出符号 | `boot.S:6` |
| `.balign N` | 对齐到 N 字节（填充 0） | `vectors.S` 每槽 0x80/0x800 |
| `.macro NAME` / `.endm` | 宏定义 | `SAVE_EL1` 等 |
| `.equ` | 定义常量 | — |
| `.byte/.word/.quad/.ascii` | 数据定义 | `user_exec.S:17 .ascii` |
| `/* */`、`//` | 注释 | 本项目统一 `/* */` |

## 1.6 汇编/S 文件与宏（读 vectors.S 必备）
`SAVE_EL1` 是 `.macro`，展开后是一大段 `stp`。宏的好处：4 个向量公共路径可复用，
且 `.macro` 支持参数（本项目宏无参，靠名字区分 EL0/EL1 版本）。
宏内的本地标签用 `\@` 或数字标签避免多次展开冲突（本项目宏内无标签，安全）。

`ldp x0,x1,[sp,#0]` 等 16 字节对齐的要求，决定了 SAVE 里每对寄存器占 16 字节
（`sp,#0/#16/#32/…/#240`），x30 单独 `str` 到 `#240`（它前后都不成对）。

# 第 2 章 ELF 与可执行文件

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
| 16 | `e_type` | 1=REL（可重定位 .o），2=EXEC（可执行），3=DYN（共享/PIE） |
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
| `p_type` | **1=PT_LOAD**（要映射进内存的段），其他（DYNAMIC/INTERP/TLS…）本项目忽略 |
| `p_flags` | 可读(R=4)/可写(W=2)/可执行(X=1) |
| `p_offset` | 段内容在文件中的偏移 |
| `p_vaddr` | 虚拟加载地址 |
| `p_paddr` | 物理加载地址（通常与 vaddr 同） |
| `p_filesz` | 文件占用字节数（要拷贝的内容量） |
| `p_memsz` | 内存占用字节数（≥ filesz，多余部分清零= .bss） |
| `p_align` | 对齐（vaddr/p_offset 都应按此对齐） |

**为什么 memsz ≥ filesz**：`.bss` 未初始化变量不占文件空间但占内存。
装载器把 `filesz` 字节拷进页后，`filesz→memsz` 之间必须清零（本项目 `alloc_page` 已清零，见 `elf.c:58-70`）。

## 2.5 Section 与 Segment 的关系
- 一个 PT_LOAD 段通常包含多个节（如 `.text+.rodata` 合成可读可执行段，`.data+.bss` 合成可写段）。
- `.bss` 节在文件里**没有内容**（`sh_offset` 指向 0），但 `memsz` 计它。

## 2.6 本项目用户程序的两种形态

### 2.6.1 扁平二进制（`user_exec.bin` → 嵌入内核）
1. `user_exec.S` 汇编出位置无关代码（只用 `adr`/寄存器，无绝对地址）；
2. `objcopy -O binary` 去掉 ELF 头 → 纯字节；
3. `make regen-user` 用 Python 转成 C 数组 `user2_elf[]` 嵌进 `user_elf.c`；
4. 运行时 `sys_exec` 判断 `user2_elf[0] != 0x7f` → 按扁平二进制：`map_page(0x400000)` 直接拷字节。

**为什么能原样运行**：代码全 PC 相对（`adr x1,msg`）+ 系统调用号硬编码，
复制到 0x400000 后，`adr` 相对 PC 算地址，msg 就在同一页内，位置无关成立。

### 2.6.2 真实 ELF（`elf_load` 路径）
`elf_load` 检测 `0x7f ELF` 魔数后：
1. 取 `e_entry` 作为入口；
2. 遍历每个 PT_LOAD；
3. 按页对齐把 `memsz` 分成若干 4KB 页，`alloc_page` + `map_page(EL0 RW)`；
4. 从 `p_offset` 拷 `filesz` 字节（截断到页边界）；
5. 多余区靠 `alloc_page` 清零保证。

**为什么不直接支持任意 ELF**：教学版只处理 PT_LOAD、假设页对齐、单段、无重定位、
无栈/堆段、无动态链接。真实 ELF 有几十种程序头类型、符号重定位、GOT/PLT 等。

### 2.6.3 为什么 init_user 字符串要逐字节构造
用户代码页是从内核函数体（编译产物）**逐字节复制**的。如果代码里有
`const char *s = "hello"`，这个指针在编译时被解析为 `.rodata` 的**绝对地址**
（如 0x4008xxxx，内核空间）。复制到用户页后指针没变，用户态访问 0x4008xxxx
会落到内核页/未映射页 → Data Abort。所以 `init_user` 把字符串在栈上逐字节拼
（`phase5/kernel.c`），栈在 0x410000 已映射，位置自然正确。

## 2.7 链接与重定位（概念层）
- **重定位**：`.o` 里的符号地址未定，链接器分配最终地址并回填。
  绝对寻址（`ldr x0,=sym`）回填完整 64 位；PC 相对（`bl`/`adr`）回填偏移。
- **链接地址 vs 加载地址**：链接地址 = 链接器假设程序要放的地址；加载地址 = 实际放的地址。
  内核两者都是 0x40080000（QEMU 规定），所以 `ldr x0,=__bss_start` 才能命中。
  若加载地址 ≠ 链接地址，绝对寻址全错（这是裸机最常见的"跑飞"原因）。
- **为什么 `.text.boot` 必须排最前**（`linker.ld:12-15`）：QEMU 从镜像首字节执行，
  第一字节必须是 `_start`。
- **`user_exec` 用 `-Ttext 0x400000`**：单独链接，让用户程序以 0x400000 为基址编译，
  加载后入口/绝对地址与链接一致。

# 第 3 章 设备树（DTB / Flattened Device Tree）

## 3.1 为什么需要设备树
x86 有 PCI/ACPI 枚举，能"发现"硬件。ARM 没有统一总线枚举——内存多大、
串口/中断控制器地址都随开发板不同。固件把"板上有什么、在哪"写成一棵**设备树**，
启动时把地址放 `x0` 传给内核（`boot.S:10` 保存，`boot.S:72` 传 `kernel_main`）。
内核自己解析才知道在什么板上、内存多大、外设在哪。

## 3.2 FDT 的物理布局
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
解析时 `name = (char *)(strings_base + nameoff)`（`dtb.c:92`）。
字符串池去重是 FDT 压缩手段（多个节点共用"compatible"等名字）。

### 3.2.4 地址编码：cell 与 #address-cells
- **cell = 32 位**。设备树用大端整数数组表示地址/长度。
- 节点属性 `#address-cells`/`#size-cells` 声明"该节点的地址/长度占几个 cell"。
  QEMU virt 的根节点为 `2+2`：64 位地址 + 64 位长度。
- `memory@40000000` 节点的 `reg = [addr_hi, addr_lo, size_hi, size_lo]` = 16 字节。
  解析：`base = hi<<32|lo`，`size = hi<<32|lo`（`dtb.c:100-101`）。

### 3.2.5 大端与小端
ARM64 是小端，但 **FDT 强制所有多字节值大端**。
`be32()` 用 `__builtin_bswap32` 交换字节序（`dtb.c:28-33`）。
这是"协议固定端序"的典型——不管 CPU 什么端序，协议说自己是什么就得转换。

## 3.3 `dtb_get_memory` 逐行（`dtb.c:66-124`）
1. 验证 magic；
2. 定位 structure/strings 块；
3. 循环读 token：
   - `0x1` BEGIN_NODE：记录 `cur_node`（节点名），跳过名字 + NUL，4 字节对齐；
   - `0x3` PROP：读 len/nameoff，取名字，若当前节点名以 `memory` 开头且属性名是 `reg` →
     按 2+2 或 1+1 或兜底解析出 base/size，返回；
   - `0x2`/`0x4`/`0x9` 处理结束/跳过；
4. 找不到返回 -1。

**为什么 `str_startswith(cur_node,"memory")`**：节点全名是 `memory@40000000`
（含地址后缀），用前缀匹配而非全等。

## 3.4 `dtb_relocate`：为什么必须搬移（`dtb.c:53-64`）
QEMU 把 DTB 放在 RAM 内（如 0x44000000）。`mm_init` 会把内核映像后所有内存
挂进空闲链表；`alloc_page` 分配后**清零**（`mm.c:37`）。若 DTB 原地不动，
极可能被分配清零 → 后续 `dtb_get_memory` 读到全 0（magic 失败）。
所以先把 ≤2MB 的 DTB 拷到静态缓冲 `dtb_copy[DTB_MAX_SIZE]`（`dtb.c:25`，
`aligned(8)`），返回新地址。

**更深的坑**：如果不清 DTB 就被覆盖，可能不是 magic 失败而是"假成功"——
恰好被别的数据填充成合法值。所以测试时若内存值怪异，先怀疑 DTB 被踩。

## 3.5 FDT 对齐规则
- 节点名、属性数据都按 4 字节对齐（`(p + 3) & ~3`）；
- DTB 本身建议按 8 字节对齐（固件/加载器约定）。

# 第 4 章 裸机 C：volatile、属性、内联汇编、位运算

## 4.1 编译器的"优化模型"与 volatile
C 标准规定：对非 volatile 对象的读写，编译器可以随意合并、重排、缓存、删除
（只要"可观察行为"一致）。这在普通程序里是优化，在裸机里是灾难：

1. **MMIO 写合并**：连续两次写串口，编译器可能只写一次（漏字符）。
2. **MMIO 读缓存**：忙等读状态寄存器，编译器可能读一次就死循环。
3. **寄存器访问重排**：先写 GICD_CTLR 再写 ISENABLER，可能被换序（配置错乱）。

**解法**：`volatile` 告诉编译器"每次访问都必须真实发生、不得合并/重排/优化掉"。
项目里 `UART0_DR/UART0_FR`（`uart.c:5-6`）、`GICC_IAR/EOIR`（`irq.c:8-9`）
全部是 `*(volatile unsigned int *)addr`。

**忙等循环为什么必须 volatile**：
```c
while (UART0_FR & (1u << 5)) {}   // 若 FR 不是 volatile，编译器可能：
                                    // 读一次 → 死循环，或直接优化掉整个循环
```

**注意**：`volatile` 管"编译器不优化"，**不管硬件层面的缓存/乱序**。
MMIO 内存类型的 Device 属性（MAIR Attr1）才保证硬件不缓存不合并。
所以裸机 MMIO = `volatile`（编译器侧）+ Device 属性（硬件侧）双保险。

## 4.2 常用 GCC 属性
| 属性 | 作用 | 项目 | 原因 |
|---|---|---|---|
| `aligned(4096)` | 变量 4KB 对齐 | 页表 `pg_l0/l1/l2_*`（`mm.c:61-64`） | MMU 要求页表基址 4KB 对齐，否则翻译错误/直接挂 |
| `aligned(8)` | 8 字节对齐 | `dtb_copy`（`dtb.c:25`） | 结构按 8 字节读安全 |
| `packed` | 取消结构体填充 | ELF 头/PHDR（`elf.c:22,33`） | 结构布局必须与文件字节精确一致，填充会错位 |
| `section(".xxx")` | 放入指定节 | `.text.boot`（`boot.S:5`） | 控制链接布局 |
| `noreturn` | 声明函数不返回 | （`while(1)` 函数可加） | 编译器优化/警告 |

**packed 的代价**：取消对齐 → 未对齐访问可能变慢或（某些平台）异常。
但 ELF 文件本来就是紧凑字节流，packed 是对的。

## 4.3 内联汇编完整语法
```c
asm volatile(
    "模板字符串；多语句用 ';' 或 '\\n' 分隔"   // %0、%1… 引用操作数
    : 输出操作数列表      // "=r"(var)：var 写回，寄存器类型
    : 输入操作数列表      // "r"(expr)：expr 装入某寄存器
    : 破坏寄存器列表      // "memory" 或 "x0","x1"… 告诉编译器这些被改
);
```

### 4.3.1 约束（constraint）
| 约束 | 含义 |
|---|---|
| `"r"` | 通用寄存器（编译器任选） |
| `"w"` | 浮点/NEON 寄存器（本项目禁用） |
| `"i"`/`"I"` | 立即数（编译期常量） |
| `"m"` | 内存操作数 |
| `"+"` | 读+写（`"+r"`） |
| `"="` | 只写 |
| `"&"` | earlyclobber（输出在全部输入使用完之前就被写，防冲突） |

### 4.3.2 clobber 列表
`"memory"` 是**编译器内存屏障**：告诉编译器这条语句会改动任意内存，
之前的内存读写不得跨过它重排/缓存。这是"软件屏障"，对应硬件屏障（dsb/isb）是两回事：
- `asm volatile("" ::: "memory")` = 只加编译器屏障，不加硬件屏障；
- 项目里的 `asm volatile("dsb sy" ::: "memory")` = 两者都加。

### 4.3.3 寄存器绑定
```c
register long x8 asm("x8") = n;   // 绑定到具体寄存器，编译器不得改道
register long x0 asm("x0") = a0;
asm volatile("svc #0" : "+r"(x0) : "r"(x8) : "memory");
```
`syscall.c`/`kernel.c` 的 `raw_syscall` 用这套：参数进 x0-x2、调用号进 x8、`svc #0`。
`"+r"(x0)` 让返回值留在 x0 读回。

## 4.4 编译器内置函数
| 内置 | 用途 |
|---|---|
| `__builtin_bswap32/64` | 字节序反转（be32 用） |
| `__builtin_unreachable()` | 声明不可达（优化/防警告） |
| `__builtin_expect(expr,1)` | 分支预测提示（性能） |
| `__builtin_clz/ctz` | 数前导零/尾零 |
| `__builtin_memcpy` 等 | 内置内存操作（freestanding 也可用） |

## 4.5 位运算惯用法（读页表/页分配代码必会）
| 表达式 | 含义 | 项目 |
|---|---|---|
| `p & ~0xFFFUL` | 清低 12 位 = 取 4KB 页基址 | 全文 `mm.c`/`proc.c` 的 `& ~0xFFFUL` |
| `(va >> 21) & 0x1FF` | L2 索引（2MB 粒度） | `map_page` |
| `(va >> 12) & 0x1FF` | L3 索引（4KB 粒度） | `map_page` |
| `(v + 4095) & ~4095UL` | 向上对齐到 4KB | `mm_init align_up` |
| `(p + 3) & ~3UL` | 向上对齐到 4 字节 | `dtb.c` token 对齐 |
| `(1UL << 6)` | 构造 AP=EL0 位 | `map_page` 调用 |
| `x >> 26 & 0x3F` | 提取 ESR 的 EC 字段 | `kernel.c` |

**为什么 `& ~0xFFFUL` 而不是 `& 0xFFFFFFFFFFFFF000`**：短且对任意 64 位输入正确；
清低 12 位就是页对齐。

## 4.6 freestanding（无 libc）注意事项
- **没有**：`stdio`/`stdlib`/`string`/`malloc`/`printf`/启动代码。
- 手写替代：`kprintf`（格式化）、`str_eq`（`dtb.c:36-43`）、页分配器、堆分配器。
- 全局变量在 `.bss`，**初值靠 `boot.S` 清零**——不保证 QEMU 冷启动给零。
- 编译选项：`-ffreestanding`（不用标准库头/不自动进 main），`-nostdlib`（不链接 libc/启动代码）。
- **`-lgcc`**：链接编译器运行时库（`__aeabi_*`、64 位除法 `__aeabi_ldivmod` 等），
  因为裸机没有 libgcc 之外的 libc 提供这些。若代码出现除法、`__udivdi3` 未定义，
  缺的就是它。

## 4.7 指针与整数转换
裸机里"地址"就是普通整数：
```c
#define UART0_DR (*(volatile unsigned int *)0x09000000UL)  // 整数→指针→解引用
unsigned long paddr = (unsigned long)pt;                    // 指针→整数
```
`alloc_page` 返回 `unsigned long`（物理地址），用时再 `(unsigned long *)paddr` 转换
（`mm.c:24` 把它当链表结点写入指针）。整数与指针同宽（AArch64 都是 64 位），
直接转换是安全且有意的。

# 第 5 章 操作系统原理（与本项目对应）

## 5.1 启动流程（boot 的五个阶段）

| 阶段 | 对应文件 | 做了什么 |
|---|---|---|
| 上电 | — | QEMU 从 EL2 开始，`x0`=DTB 地址 |
| 早期汇编 | `boot.S` | 多核停车、判断 EL、EL2→EL1、清 BSS、内核栈、`VBAR_EL1` |
| 架构初始化 | `phase1 mm.c` | MMU/页表/MAIR/TCR |
| 堆 | `heap.c` | kmalloc/kfree |
| 中断 | `gic.c`/`timer.c` | GIC 初始化、定时器 |
| 进程/线程 | `proc.c` `sched.S` | 创建/切换/调度/退出 |
| 系统调用 | `syscall.c` `vectors.S` | SVC 陷入分发 |

**boot.S 每步为什么**：
1. **多核停车**：`mpidr_el1[1:0]` 是核号（`boot.S:14-15`），非 0 核 `wfe` 死等。
   为什么：多核同时初始化共享变量（BSS、页表）会竞争；先单核跑通最简单。
2. **降 EL**：QEMU 可能 EL2 启动。EL1 内核不该跑在 EL2（特权高、行为不同）。
   `drop_to_el1` 用标准"eret 模板"（设 HCR/ELR/SPSR → eret）。
3. **清 BSS**：`.bss` 变量初值必须 0（C 语义），硬件不保证。`__bss_start→__bss_end` 逐 8 字节写 0
   （`boot.S:51-59`）。
4. **内核栈**：C 函数要栈。`sp = stack_top`（`linker.ld` 里 `.bss` 尾部预留 64KB）。
5. **装向量表**：`VBAR_EL1 = exception_vectors` + `isb`——不装的话异常直接进默认地址（可能死循环）。
6. **调 C**：`bl kernel_main(dtb)`。

## 5.2 中断处理（GIC + 向量表 + 现场保存）

### 5.2.1 中断完整路径
```
外设（定时器 PPI27 触发）
 → GIC Distributor（记录 pending）
 → CPU Interface（向 CPU 发 IRQ 信号）
 → CPU 硬件：PC 跳到 VBAR_EL1+0x480（EL0 IRQ 槽），DAIF.I 置 1
 → SAVE_EL0/EL1 保存 34 个寄存器到栈
 → handle_irq(regs)：读 GICC_IAR 得中断号
    → 是 27/30：tick++，timer_reload 重装定时器，schedule() 切换任务
 → 写 GICC_EOIR 通知 GIC"处理完"
 → RESTORE 恢复现场
 → eret 返回被中断点
```

### 5.2.2 GIC 概念（GICv2）
- **Distributor（GICD）**：总闸。每个中断有：使能（ISENABLER）、挂起（ICPENDR）、优先级（IPRIORITYR）、类型（ITARGETSR）。
- **CPU Interface（GICC）**：每核一个。核心寄存器：
  - `GICC_IAR`（读）：读出"当前该处理的中断号"，读它也确认中断送达；
  - `GICC_EOIR`（写）：写回中断号，通知"处理完毕"——**漏写 EOIR 会导致中断不再触发**；
  - `GICC_PMR`：优先级掩码（低于此值的中断被忽略）；`GICC_CTLR`：使能 CPU 接口。
- **中断号**：SGI 0-15（核间）、PPI 16-31（每核私有，本项目定时器 PPI27）、SPI 32+（共享外设）。

**本项目初始化**（`phase2/gic.c`）：
```
GICD_CTLR=0 → 关 Distributor 再配置
ISENABLER0 |= (1<<27)|(1<<30)   ← PPI27 虚拟定时器 + PPI30 物理（本代码用 27）
GICD_CTLR=3 → 开 Distributor（允许组0+组1）
GICC_CTLR=1 → 开 CPU 接口
GICC_PMR=0xFF → 优先级掩码全放行
```

**ISENABLER 位计算**：`ISENABLER(n) = 0x100 + 4*n`，每个寄存器管 32 个中断。
PPI27 → 组 0（0-31）→ `ISENABLER0` 的 bit27。`gic_enable_irq(irq)` 泛化：
`n = irq>>5`、`bit = irq&31`。

### 5.2.3 为什么现场要保存全部寄存器
中断会把正在运行的任何程序打断。程序可能运行到任意指令（寄存器都有活值）。
不保存/恢复，返回后程序看到寄存器被内核改过 → 崩溃。所以 SAVE 保存 34 个寄存器
（31 通用 + sp + pc + pstate），RESTORE 完全恢复再 eret。

### 5.2.4 定时器与时间片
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

### 5.3.2 cpu_switch_to 偏移表（`phase3/4/5 sched.S`）
```c
struct cpu_context {
    unsigned long x19;   /* @0   */
    unsigned long x20;   /* @8   */
    ... 
    unsigned long fp;    /* @80  */
    unsigned long sp;    /* @88  */
    unsigned long pc;    /* @96  */
};                        /* 共 104 字节 */
```
汇编侧：
```asm
stp x19,x20,[x0,#0]   ; x0=prev，存
...
stp x29,x2,[x0,#80]   ; x29=fp，x2 先暂存 sp
str x30,[x0,#96]      ; lr→pc
...（对称恢复 next）
mov sp,x2
ret                   ; 跳到 next 的 pc（lr）
```
**第一次切入 vs 后续切入**：
- 后续：`pc` = 上次被 `cpu_switch_to` 保存的返回地址，`ret` 回到上次停下的地方。
- 首次：`pc` = `thread_start`（新线程入口），x19 = 线程函数。`ret` 到 `thread_start`。

### 5.3.3 调度器（`proc.c schedule`）
```
schedule():
  cur = current 槽位
  从 cur 的下一个开始找 RUNNABLE 任务
  找到：next.state=RUNNING；prev（若 RUNNING）→ RUNNABLE
        current=next
        （phase5 还切 TTBR0 页表 + tlbi）
        cpu_switch_to(prev,next)
  没找到：直接返回（保持 current）
```
**调用时机**：定时器 IRQ 里（时间片到）；`thread_exit` 主动退出时；`sys_wait` 等待子进程时。
**为什么 IRQ 里能安全调度**：handle_irq 在已保存现场、IRQ 关闭（DAIF.I=1）状态下执行，
schedule 切走的 next 会在 `ret_from_irq` 恢复自己的现场——对 next 来说就像"上次被打断后继续"。

### 5.3.4 线程状态机
| 状态 | 含义 | 转换 |
|---|---|---|
| FREE | 槽位空 | → RUNNABLE（创建） |
| RUNNABLE | 就绪，等待 CPU | → RUNNING（schedule 选中） |
| RUNNING | 正在跑 | → RUNNABLE（时间片到/让出）；→ ZOMBIE（退出） |
| ZOMBIE | 已退出，资源待回收 | → FREE（wait 收割） |

### 5.3.5 线程退出与 UAF（本项目最经典的坑）
`thread_exit` 不能 `free_page(current->kstack)`——栈正被自己用，free 后继续访问
就是 use-after-free（崩溃或内存被别的线程用坏）。修复方案（`phase3 proc.c`）：
1. `thread_exit` 把 kstack 记入全局 `zombie_stacks` 链表（`zombie_push`）；
2. 立即 `irq_disable(); schedule();` 切走，绝不在退出线程栈上操作；
3. **下一个获得 CPU 的线程**在切入时（`thread_start` 首行 `bl reap_zombie_stack`）
   或切换返回处，把 `zombie_stacks` 全部 `free_page`。
这样"退出的栈"总是由"别的人"在"不是那块栈"的上下文里释放，安全。

## 5.4 进程与内存隔离（phase5）

### 5.4.1 进程 = 线程 + 地址空间
```c
struct task_struct {
    int tid, parent_tid, state, exit_code;
    unsigned long kstack;   /* 内核栈（每进程一页） */
    unsigned long ustack;   /* 用户栈物理页 */
    unsigned long *pg_dir;  /* 进程页表（TTBR0 内容） */
    struct cpu_context cpu_context;
};
```

### 5.4.2 用户地址空间
```
0x40000000+128MB 内核 RAM（TTBR1 共享，2MB 块，仅 EL1）
0x400000         用户代码页（4KB，EL0 RWX）
0x410000         用户栈页（4KB，EL0 RW）
```
- `create_user_pgdir`（`mm.c:124-141`）：分配 L0/L1/L2 三页，私有低半 + 共享高半
  （`l1[1] = pg_l1[1]` 指向内核的 L2_ram，`l1[0]` 私有指向用户 L2）。
- `map_page`（`mm.c:168-187`）：沿 `pg_dir` 下钻，缺 L3 就 `alloc_page` 现建。

### 5.4.3 切换地址空间（`proc.c schedule`）
```c
if (next->pg_dir) {
    msr ttbr0_el1, next->pg_dir;   // 换用户空间页表
} else {
    msr ttbr0_el1, kernel_pgdir;   // 内核线程用共享内核页表
}
tlbi vmalle1; dsb sy; isb;         // 刷 TLB
cpu_switch_to(prev,next);
```
**为什么每次都要刷 TLB**：TTBR0 换了，旧 VA→PA 缓存可能指向旧进程物理页。
不刷 → 新进程可能看到旧进程内存（安全/正确性双重问题）。

### 5.4.4 fork：复制（本项目教学版）
- 沿父页表下钻 L0→L1→L2→L3，逐页 `alloc_page` + 内容复制 + `map_page` 到子页表
  （`proc.c sys_fork`）。
- 复制 trapframe 到子内核栈顶（`child_regs`），子 `x0=0`（fork 返回 0 给子进程）。
- 子 `cpu_context.pc = ret_from_fork`（首次切入直接 RESTORE_EL0 进 EL0，不经过 thread_start）。
- **回滚**：中途 `alloc_page` 失败，用 `copied[]` 记录已复制的页，逐个 `free_page`，
  再释放 kstack/pgdir——避免泄漏（`proc.c:151-157`）。**这是修复过真实 bug 的地方**：
  原代码误释放父进程页（双 free/破坏父进程），现在只释放子进程自己的页。

### 5.4.5 exec：替换镜像
- 释放旧代码页 `0x400000`（`free_page` + 清 L3 PTE）；
- 保留用户栈页 `0x410000`（或重新 `map_page` 回 `current->ustack`）；
- 载入新镜像（ELF 或扁平），重设 `regs->pc`（新入口）、`regs->sp`（用户栈顶）；
- `tlbi vmalle1; dsb sy; isb` 让新页表生效；
- 返回到用户态后从新入口执行。
- **失败语义**：`elf_load`/`alloc_page` 失败返回 -1，且**不破坏原现场**（先判再改）。

### 5.4.6 wait 与收割
- `sys_wait`：循环扫描子进程，遇到 ZOMBIE 就回收（`free_page` 子 kstack +
  `free_user_pgdir` 子页表/数据页），置 FREE，返回 tid；
- 无子进程返回 -1；有但未退出 `schedule()` 让出等它。
- **僵尸/孤儿**：`thread_exit` 把 state 设 ZOMBIE 但不立即回收；`exit_code` 留给父进程读。
  孤儿（父先退）收养给 tid=1（`proc.c:118`）。这保证 ZOMBIE 总有父可收割，不会永远泄漏。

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
- **调用号放 x8**（Linux 惯例）：`syscall.c` 用 `regs->x[8]` 取。
- **参数在 x0-x2**（本项目最多 3 个）。
- **返回值写回 `regs->x[0]`**：`eret` 后用户读 x0 即结果（`syscall.c:51`）。
- **`svc #0` 的立即数被忽略**——`x8` 才是调用号（这是常见误解）。
- `raw_syscall`（`kernel.c`）用内联汇编封装，C 用户程序（init_user）直接调。

## 5.6 同步与并发（本项目用"关中断"当锁）

裸机单核下，"原子"就是"关中断"：
```c
irq_disable();   // msr daifset,#2  → 时钟 IRQ 不再进来
...临界区...
irq_enable();    // msr daifclr,#2
```
**为什么这够用**：单核上能被并发打断的只有中断。关中断 = 独占 CPU 直到重开。
`thread_exit` 里 `irq_disable()` 后再 `schedule()`，保证"切走前栈不被 IRQ 处理"
（`proc.c:120-121`）。
**局限**：多核下关中断只关本核，需要真锁。本项目单核教学版不做多核。

## 5.7 本项目与真实内核的差距
| 方面 | 本项目 | 真实内核 |
|---|---|---|
| 调度 | 全局数组 + 轮转 | 多级队列、优先级、CFS |
| 内存 | 固定 2MB+4KB，无虚拟内存 | 交换、mmap、写时复制 |
| fork | 全复制 | COW（写时复制，页表共享+只读陷阱） |
| 同步 | 关中断 | 自旋锁/信号量/RCU |
| 文件/设备 | 无 | VFS/驱动模型 |
| 中断 | 单一处理器、无嵌套 | 多核、可重入、bottom-half |

## 5.8 用户态地基（phase6）

P6 让"用 gcc 编译的真 C 程序"跑起来。以下是本阶段沉淀的八个机制。

### 5.8.1 缺页 → 杀进程（不是死机）
用户态同步 abort（ESR EC=0x20/0x21/0x24/0x25 且 SPSR.M 为 EL0）不再 `while(1)`，
而是打印 `PID/PC/FAR/EC` → 置 ZOMBIE + 孤儿收养 → `reap_task` 回收 kstack/pg_dir/fp_ctx
→ `schedule()` 切走。**这是 P10 COW/demand paging 的同一入口**：届时在此加"能否解决
缺页"的分支（能就服务，不能才杀）。判定来自 `SPSR_EL1.M[3:2]==0`（EL0t）。
内核 fault（M 为 EL1）仍打印 + 停机，保持 P5 行为。

### 5.8.2 ABI 初始栈布局（AAPCS64 / ELF 约定）
`build_user_stack` 在用户栈页（0x410000 向下）从高到低放：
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
`sys_execve(path, argv, envp)`：先把用户 argv/envp 逐项 `copy_from_user` 进内核缓冲，
再用 `build_user_stack` 构造新栈，重设 `regs->pc/sp`。**先拷参数、再丢旧镜像、最后加载**
——坏指针（`-EFAULT`）或未知程序（`-ENOENT`）不会破坏旧现场。path 目前是"嵌入程序名"
（查 prog_hello/crash/float 表），P8 接 VFS 后改为按路径打开。

### 5.8.4 CPACR_EL1 / FPU
`CPACR_EL1.FPEN=11`（bit20/21）放行 EL0/EL1 浮点。`struct fp_context`
（q0-q31 + fpcr + fpsr，一页/线程）挂 `task_struct.fp_ctx`，`cpu_switch_to` 里
eager 保存/恢复（首次切入 `ret_from_fork` 也恢复）。**关键前提**：内核编译带
`-mgeneral-regs-only` 永不碰 FP，所以切走时的 FP 寄存器就是纯用户状态。
进阶（lazy）：首次用 FP 再 trap 保存，省内存但需"首用陷阱"分发。

### 5.8.5 brk 堆
`task` 增 `brk_start/brk`。`SYS_BRK(addr)`：`addr==0` 查询；增长按页 `map_page`
（EL0 RW）；收缩 `free_page`+清 PTE；低于堆底拒绝。fork 继承 `brk_start/brk` 与全部
用户页（代码/栈/堆），exec 重置堆。最小记录，不建 VMA（P10+ 再说）。

### 5.8.6 copy_from_user / copy_to_user
逐页下钻当前进程页表：必须映射为 4KB 页且 AP=01（EL0 RW），否则返回 `-EFAULT`。
校验通过后才逐字节拷贝——内核（EL1）访问 EL0 页不受 AP 限制，故不会 fault。
设计取舍：真实 Linux 用"异常表 fixup"（访问时捕获 fault 修正），本项目用范围预校验，
教学直观，且 P10 引入 COW 时只需更新这一个函数。

### 5.8.7 sys_call_table + 负 errno
分发从 `switch` 改为查 `static const syscall_fn sys_call_table[]`（C99 指定初始化器），
越界/未实现项 → `-ENOSYS`。返回值统一负 errno（Linux 风格）：成功 `>=0`（write 返回
字节数），失败为负值（`-EFAULT`/`-ENOSYS`/`-EBADF`/`-ENOMEM`/`-ECHILD`/`-ENOENT`）。
用户侧约定（P7 libc 落地）：`ret<0 → errno=-ret, return -1`。

### 5.8.8 异常返回必须"寄存器全保真"
`RESTORE_EL0/EL1` 除了恢复 31 个通用寄存器，还要用寄存器暂存 ELR/SPSR/sp_el0 写入
系统寄存器。**旧实现用 `ldp x1,x2,[sp,#256]` 装 ELR/SPSR，把用户 x1/x2 覆盖成
pc/pstate**——P5 用户代码经过真实函数调用（编译器把 x1/x2 当破坏）侥幸没事；
P6 把 syscall 内联进用户程序后暴露。修复：用 x0/x1 写系统寄存器后，**最后**从栈
重新载入用户 x0/x1。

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
| `-kernel` | 加载裸二进制到 0x40080000 并执行 | 与 linker.ld 基址一致 |
| `-S -s` | 启动即挂起 + 开 gdb 端口 1234 | 调试 |

## 6.2 virt 平台硬件地址
| 设备 | 基址 | 中断 | 说明 |
|---|---|---|---|
| RAM | `0x40000000` | — | 128MB；内核 `0x40080000`；DTB 由固件放在 RAM 某处 |
| UART0 (PL011) | `0x09000000` | SPI 33 | `DR@0`、`FR@0x18` |
| GICD | `0x08000000` | — | Distributor |
| GICC | `0x08010000` | — | CPU Interface |
| 定时器 | — | PPI 27（虚拟）| 62.5MHz |

## 6.3 运行验证
- 启动即打印 `Hello GeOS Phase N!`；
- 各阶段预期输出见 8.4 验证清单；
- 无输出/卡死的排查：加 `-d in_asm` 看反汇编，或 `-d int` 看中断，或 GDB 单步。

## 6.4 QEMU 与真实硬件的差别（本项目适配点）
1. **启动 EL 不同**：QEMU 可 EL1 或 EL2 启动，`boot.S` 兼容两种。
2. **内存内容**：QEMU 冷启动 RAM 可能非零，所以 BSS 显式清零。
3. **DTB**：QEMU 传的设备树在 RAM 中，且会被后续分配覆盖 → 必须先 `dtb_relocate`。
4. **GIC 版本**：virt 用 GICv2（GICC/GICD MMIO），真实 SoC 常是 GICv3（系统寄存器）。
5. **定时器**：QEMU 虚拟定时器行为稳定，真实硬件各有差异。

# 第 7 章 编译与链接

## 7.1 工具链流程
```
user_exec.S ─as─→ user_exec.o ─(gcc -Ttext)─→ user_exec.elf ─objcopy─→ user_exec.bin
boot.S ─as─→ boot.o ┐
vectors.S ─as─→ vectors.o │
sched.S ─as─→ sched.o ├─(gcc -T linker.ld)─→ kernel.elf ─objcopy─→ kernel.bin
*.c ─gcc -c─→ *.o ─────┘
```
- `as` 汇编器：`.S`（需预处理的汇编）→ `.o`（可重定位目标文件）。
- `gcc -c` 编译器：`.c` → `.o`。
- `gcc -T` 链接器：`.o` 们 → 可执行 ELF（分配地址、解析符号、合并节）。
- `objcopy -O binary`：剥掉 ELF 头 → 裸字节（`.bin`）。

## 7.2 编译选项详解（`Makefile:8-9`）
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
比如把清页表循环向量化（`mm.c:68` 注释）。EL1 默认未启用 FP/SIMD，
一执行 `fmov`/`dup` 等就触发 `ESR.EC=0x00 Unknown` 异常（phase1 曾踩坑）。
这个选项让编译器只敢用通用寄存器。

## 7.3 链接脚本（`linker.ld`）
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
在汇编里 `ldr x0,=__bss_start`（`boot.S:52-53`）取它们的**地址**。
C 里用 `extern char __bss_start[]; (unsigned long)__bss_start`（`mm.c:5,20`）。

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
| 链接后跑飞 | 基址/入口/布局错 | 核对 linker.ld 基址、`.text.boot` 顺序 |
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
| 一开 MMU 就挂 | 页表未 4K 对齐/描述符位错/没 identity | `nm` 查 `pg_l0` 对齐；对照 `mm.c` 9 步 |
| 跑飞（PC 乱） | 链接基址错/栈不对齐/LR 被覆盖 | 基址 0x40080000；`ALIGN(16)`；看栈是否越界 |
| 定时器不触发 | DAIF.I 没开/ISENABLER 没使能/漏 EOIR | `daifclr`（sched.S）；`gic.c`；`irq.c` 末尾 EOIR |
| Tick 跳秒 | 没重载 `cntv_tval_el0` | `timer_reload` 在 IRQ 里 |
| 系统调用返回错 | 返回值没写回 `regs->x[0]` | `syscall.c:51` |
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

按顺序读：`basics` → `phase0` → `phase1` → `phase2` → `phase3` → `phase4` → `phase5`。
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
| 启动流程 | 5.1 + `boot.S` |
| 中断/GIC | 5.2 + `phase2/gic.c`、`irq.c` |
| 上下文切换/调度 | 5.3 + `phase3/sched.S`、`proc.c` |
| 进程/fork/exec/wait | 5.4 + `phase5/proc.c` |
| 系统调用 ABI | 5.5 + `syscall.c`、`kernel.c` |
| 用户态地基（缺页杀进程/初始栈/execve 传参/FPU/brk/copy_from_user/表分发/负 errno） | 5.8 + `phase6/*.c`、`phase6/*.S` |
| 关中断同步 | 5.6 |
| QEMU 平台 | 第 6 章 |
| 编译链接 | 第 7 章 + `Makefile`、`linker.ld` |
| 调试与故障排查 | 第 8 章 |
| 串口/打印/堆 | `phase1/uart.c`、`kprintf.c`、`heap.c` |
| 运行验证 | 各 `phaseN.md` + 8.5 |








