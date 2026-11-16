# ld 链接脚本完全指南

> 本文是纯知识性文档，与任何具体项目无关，系统讲解 GNU ld 链接脚本（linker script）的语法、机制、惯用法、调试与陷阱。
> 阅读前提：了解 C 程序的编译链接流程（`.c` → `.o` → 可执行文件）、ELF 文件的基本概念（节表、符号表、程序头）、命令行基本操作。
> 本文默认对象是 GNU binutils 的 `ld`（BFD 链接器）。文中示例多为独立片段；涉及具体地址/架构处会明确标注。§12.1、§12.2 是可直接保存使用的完整示例，其余为演示片段。

---

## 目录

1. [链接器与链接脚本概述](#1-链接器与链接脚本概述)
2. [链接过程基础](#2-链接过程基础)
3. [脚本的调用与生效](#3-脚本的调用与生效)
4. [脚本总体结构与词法](#4-脚本总体结构与词法)
5. [SECTIONS：输出段与输入段](#5-sections输出段与输入段)
6. [位置计数器与符号赋值](#6-位置计数器与符号赋值)
7. [MEMORY 命令与内存区域](#7-memory-命令与内存区域)
8. [表达式与内建函数](#8-表达式与内建函数)
9. [程序头 PHDRS 与段映射](#9-程序头-phdrs-与段映射)
10. [其他顶层命令](#10-其他顶层命令)
11. [常见段名与工具链约定](#11-常见段名与工具链约定)
12. [综合示例](#12-综合示例)
13. [调试与诊断](#13-调试与诊断)
14. [常见陷阱](#14-常见陷阱)
15. [附录：速查表](#15-附录速查表)
16. [参考](#16-参考)

---

## 1. 链接器与链接脚本概述

### 1.1 链接器的职责

编译器把每个 `.c` 源文件翻译成目标文件（`.o`）。目标文件里已经有机器的指令和数据，但地址尚未确定、跨文件的符号尚未解析。**链接器（linker）** 的职责就是把这些目标文件"拼"成一个可执行文件（或共享库、或另一个目标文件）：

1. **符号解析（symbol resolution）**：把每个未定义引用（undefined reference）关联到某个目标文件或库中唯一的定义（definition）。
2. **重定位（relocation）**：修正指令/数据中那些"地址待定"的位置，填入最终的地址或偏移。
3. **节合并与布局（layout）**：把多个输入文件里的同名节合并成一个输出节，并按一定顺序、对齐和地址摆放。
4. **生成输出**：写出 ELF 可执行文件，包括节表、符号表、程序头（program header）。

其中第 3、4 步"怎么摆放、摆到哪里"由**链接脚本（linker script）** 控制。

### 1.2 为什么需要链接脚本

对普通的桌面程序，链接器自带的**默认脚本**通常够用。但在以下场景必须自定义：

- **裸机/嵌入式**：没有操作系统加载器，程序必须链接到芯片规定的固定地址（如 Flash 起始处），并区分"运行地址"和"加载地址"。
- **内核**：需要精确控制入口、对齐（页大小）、以及各个段在虚拟地址空间中的位置。
- **自定义段**：把某些函数/数据放到特殊位置（如中断向量表、DMA 缓冲区）。
- **裁剪输出**：丢弃 `.comment`、`.note.*` 等无用节，或把节按属性重排以减少页对齐浪费。
- **定义链接期符号**：如 `__bss_start`、`_end`，供启动代码清零 BSS、初始化堆栈。

### 1.3 GNU ld 与 lld

| 链接器 | 提供方 | 对链接脚本的支持 |
| --- | --- | --- |
| `ld` / `ld.bfd` | GNU binutils | 最完整，本文对象 |
| `ld.gold` | GNU binutils | 支持常用子集，部分命令不支持 |
| `ld.lld` | LLVM | 支持常用子集，细节与 GNU 有差异 |
| `ld`（Apple） | Xcode | 完全不同，用 `-order_file` 等，不读 GNU 脚本 |

本文所有语法默认指 **GNU ld（BFD）**。交叉工具链里通常叫 `aarch64-elf-ld`、`arm-none-eabi-ld` 等。查看版本：

```sh
ld --version
# GNU ld (GNU Binutils) 2.47 ...
```

### 1.4 一个最小脚本长什么样

```ld
/* 最小的链接脚本：描述四个基本段 */
ENTRY(_start)

SECTIONS
{
    . = 0x40000000;          /* 起始地址 */
    .text : { *(.text) }     /* 所有输入文件的 .text 合并到此 */
    .rodata : { *(.rodata) }
    .data : { *(.data) }
    .bss : { *(.bss) }
}
```

语法要点：`/* */` 是注释，`SECTIONS { ... }` 里逐条描述输出段，每条命令用换行分隔，符号赋值以 `;` 结尾。

---

## 2. 链接过程基础

### 2.1 输入、输出与符号解析

一次链接的输入包括：若干目标文件（`.o`）、静态库（`.a`）、共享库（`.so`）。链接器维护一张全局符号表：

- 遇到**定义**就登记；
- 遇到**引用**就查找定义；
- 静态库按需"抽取"成员：只有被引用的成员才会被拉入链接（这是链接顺序敏感的原因）。

输出可以是：

- 可执行文件（`ET_EXEC`，固定地址）或位置无关可执行文件（`ET_DYN`，PIE）；
- 共享库（`ET_DYN`）；
- 可重定位目标文件（`ld -r`，把多个 `.o` 合并为一个 `.o`）。

### 2.2 节（section）与段（segment）

ELF 有两种"视图"：

- **节（section）**：链接视图，`readelf -S` 可见。如 `.text`、`.data`、`.rodata`、`.bss`、`.init_array`。节是链接器合并与重定位的单位。
- **段（segment / program header）**：执行视图，`readelf -l` 可见。如 `PT_LOAD`、`PT_DYNAMIC`。内核加载器按段把文件映射进内存。

一个段通常包含多个节。链接脚本的 `SECTIONS` 命令操作**输出节**，`PHDRS` 命令操作**段**。

### 2.3 VMA 与 LMA

每个输出节有两个地址：

- **VMA（Virtual Memory Address，虚拟内存地址）**：程序运行时该节应当所在的地址。链接脚本里的"地址"默认指 VMA。
- **LMA（Load Memory Address，加载内存地址）**：该节在加载时（被烧录/拷贝）所在的位置。

对于 ROM 启动的嵌入式程序，`.data` 的初值必须存放在只读的 Flash（LMA 在 Flash），运行时又要位于可写的 RAM（VMA 在 RAM）。启动代码负责把数据从 LMA 拷贝到 VMA：

```
Flash:  [ .text ][ .data 的初值 ]        <- .data 的 LMA
RAM:            [ .data ]  [ .bss ]      <- .data 的 VMA
                  ^ 启动代码从 Flash 拷贝过来
```

链接脚本用 `AT(...)` 或 `AT>region` 指定 LMA，并用脚本内建函数 `LOADADDR()` 把 LMA 赋给符号，C 代码再引用这些符号：

```c
extern char _etext, _data, _edata, _bstart, _bend;

/* 把 .data 初值从 ROM 拷到 RAM */
for (char *src = &_etext, *dst = &_data; dst < &_edata; )
    *dst++ = *src++;

/* 清零 BSS */
for (char *dst = &_bstart; dst < &_bend; dst++)
    *dst = 0;
```

### 2.4 默认脚本

不指定脚本时，链接器使用内置的默认脚本。可用 `ld --verbose` 打印。默认脚本大体按"文本类节 → 只读数据 → 数据 → BSS"排列，并把它们放进 `PT_LOAD` 段。理解默认脚本有助于判断何时需要覆盖它。

---

## 3. 脚本的调用与生效

### 3.1 命令行调用

```sh
# 直接用 ld
ld -T script.ld -o app.elf start.o main.o

# 等价的写法
ld --script=script.ld -o app.elf start.o main.o
```

### 3.2 通过 gcc 驱动

用 gcc 当驱动时，脚本通过 `-Wl,` 传给底层 `ld`：

```sh
gcc -Wl,-T,script.ld -o app.elf start.o main.o
gcc -Wl,-Map=app.map -Wl,--gc-sections -o app.elf *.o
```

注意 `-Wl,-T,script.ld` 中逗号分隔，脚本路径不能含逗号。

### 3.3 常用覆盖选项

| 选项 | 作用 |
| --- | --- |
| `-T script` | 指定链接脚本 |
| `-dT script` | 把 `script` 作为默认脚本（处理延迟到命令行其余部分之后），等价 `--default-script` |
| `-Ttext addr` | 覆盖 `.text` 段基址（等价于 `--section-start=.text=addr`） |
| `-Tdata addr` | 覆盖 `.data` 段基址 |
| `-Tbss addr` | 覆盖 `.bss` 段基址 |
| `-e symbol` | 指定入口符号 |
| `-Map file` | 生成 map 文件，记录节与符号的最终地址 |
| `-o file` | 指定输出文件名 |
| `-r` | 可重定位输出（部分链接） |
| `-s` / `-S` | 去掉全部/调试符号 |

### 3.4 查看默认脚本

```sh
ld --verbose | sed -n '/^=========/,/^=========/p'
```

`--verbose` 会把默认脚本连同版本信息一起打印，是学习脚本和"抄默认行为"的最佳资料。

### 3.5 脚本与命令行的优先级

一般规律：**命令行选项优先于脚本内的对应命令**。例如 `-o` 优先于脚本里的 `OUTPUT()`，`--oformat` 优先于 `OUTPUT_FORMAT()`。但 `-T` 指定的脚本会替换默认脚本（**除非脚本里含 `INSERT`**）；若要在默认脚本基础上增补，用 `-T` 配合 `INSERT`。`-dT`（`--default-script`）用于设置默认脚本并延迟其处理。

---

## 4. 脚本总体结构与词法

### 4.1 顶层命令

一个链接脚本由若干**顶层命令**组成，顺序不敏感（少数除外）。常见顶层命令：

```ld
ENTRY(_start)                     /* 入口符号 */
OUTPUT_FORMAT("elf64-littleaarch64")
OUTPUT_ARCH(aarch64)
MEMORY { ... }                    /* 声明内存区域 */
SECTIONS { ... }                  /* 描述输出段布局 */
PHDRS { ... }                     /* 自定义程序头 */
VERSION { ... }                   /* 符号版本（共享库） */
```

`SECTIONS`、`MEMORY`、`PHDRS`、`VERSION` 内部又有各自的子命令。完整清单见 §10 与 §15.1。

### 4.2 注释与空白

注释使用 C 风格：

```ld
/* 这是注释 */
SECTIONS { /* 也可以行内 */ }
```

空白（空格、换行、制表符）一般只作分隔符，可以自由排版。但少数地方必须用空白消歧：例如赋值号 `=` **前面必须有空白**，`x = 5;`、`x =5;` 合法，而 `x=5;`、`x= 5;` 会报 syntax error；又如 `-` 在表达式里有歧义时也需注意。

### 4.3 大小写与符号命名

- 关键字（`SECTIONS`、`ENTRY`、`ALIGN` 等）**大小写敏感**，必须大写。
- 符号名可含字母、数字、`_`、`.`、`$`、`-` 等。为避免与 C 冲突，链接期符号常用 `__bss_start`、`_etext` 这类带下划线的名字。
- 若符号名含特殊字符，或与 `SECTION` 等关键字同名，可用双引号包裹：`"SECTION" = 9;`。
- C 代码引用链接脚本定义的符号时，声明为 `extern char sym[];` 或 `extern char sym;`，用 `&sym` 取地址（符号本身是地址，不是变量值）。

### 4.4 语句分隔

- 符号赋值以 `;` 结尾：`_end = .;`
- 输出段描述用 `{ ... }`，其后可跟 `>region` 等属性，无需分号。
- `MEMORY` 中每个区域定义以换行分隔，`ORIGIN = x, LENGTH = y` 用逗号。
- 同一行可写多条语句，但为可读性通常一行一条。

---

## 5. SECTIONS：输出段与输入段

`SECTIONS` 是链接脚本的核心，它把输入文件的节映射到输出节，并决定它们在内存中的位置。

### 5.1 输出段描述语法

```ld
SECTIONS
{
    output-section [address] [(type)] :
        [AT(lma)] [ALIGN(align)] [SUBALIGN(subalign)]
        {
            output-section-command
            ...
        } [>region] [AT>lma_region] [:phdr ...] [=fillexp]
}
```

方括号表示可选。一个最简单的例子：

```ld
SECTIONS
{
    .text 0x40000000 : { *(.text) }
    .data : { *(.data) }
    .bss : { *(.bss) }
}
```

`.text` 被显式指定从 `0x40000000` 开始；`.data`、`.bss` 未指定地址，由链接器接续摆放。

### 5.2 输入段描述符

花括号内的每条命令通常是一个**输入段描述符**，形如：

```ld
文件名(节名模式)
```

- `*(.text)`：`*` 匹配所有输入文件，把它们的 `.text` 收进来。
- `main.o(.text)`：只取 `main.o` 的 `.text`。
- `libfoo.a:bar.o(.data)`：取静态库 `libfoo.a` 中 `bar.o` 的 `.data`。
- `*(.text .text.*)`：一次匹配多个模式。

文件名和节名都可以是通配符。链接器按脚本中出现的**先后顺序**处理，**第一个匹配生效**。因此下面第二行永远不会命中：

```ld
.data : { *(.data) }
.data1 : { data.o(.data) }    /* 已被上一行的 * 吃掉 */
```

### 5.3 通配符与 EXCLUDE_FILE

通配符与 shell 类似：

| 模式 | 含义 |
| --- | --- |
| `*` | 匹配任意长度字符 |
| `?` | 匹配单个字符 |
| `[chars]` | 匹配集合中任一字符 |
| `[a-z]` | 匹配范围内字符 |
| `\` | 转义下一个字符 |

注意：**文件名通配符只匹配命令行或 `INPUT` 中显式出现的文件**，链接器不会去目录里展开通配符。

`EXCLUDE_FILE` 用于排除某些文件：

```ld
*(EXCLUDE_FILE (*crtend.o *crtbegin.o) .ctors)
```

排序命令可以嵌在 `EXCLUDE_FILE` 外面，反之不行：

```ld
*(SORT_BY_NAME(EXCLUDE_FILE(foo) .text*))    /* 合法 */
*(EXCLUDE_FILE(foo) SORT_BY_NAME(.text*))    /* 非法 */
```

还可用 `INPUT_SECTION_FLAGS` 按输入节的 ELF 标志过滤，只收符合条件的节：

```ld
INPUT_SECTION_FLAGS(SHF_EXECINSTR) *(.text*)   /* 只收可执行节 */
```

### 5.4 排序命令

默认按输入顺序摆放。用排序命令可改变顺序：

| 命令 | 作用 |
| --- | --- |
| `SORT_BY_NAME` | 按名称升序 |
| `SORT_BY_ALIGNMENT` | 按对齐降序（大对齐在前，减少填充） |
| `SORT_BY_INIT_PRIORITY` | 按 GCC `init_priority` 数值升序；对旧式 `.ctors`/`.dtors`，节名后缀是 `65535 - init_priority` |
| `SORT` | `SORT_BY_NAME` 的别名 |
| `SORT_NONE` | 禁用命令行 `--sort-section` 的排序 |
| `REVERSE` | 反转排序（不支持反转 `SORT_BY_ALIGNMENT`） |

示例：

```ld
.init_array :
{
    KEEP(*(SORT_BY_INIT_PRIORITY(.init_array.*)))
}
```

排序命令只接受单个通配模式，多个模式要分别写：

```ld
*(REVERSE(.text*))
*(REVERSE(.init*))
```

### 5.5 KEEP 与垃圾回收

使用 `--gc-sections` 时，链接器会删除"从入口不可达"的节。`KEEP()` 强制保留，常用于 `init_array`、向量表、中断表：

```ld
KEEP(*(.init))
KEEP(*(SORT_BY_NAME(.ctors)))
```

典型被误删的段：`.init_array` / `.fini_array`（构造函数与析构函数），因为它们不被 `main` 直接引用。只要用到 `--gc-sections`，这些段就应加 `KEEP`。

### 5.6 COMMON 与 /DISCARD/

- `*(COMMON)`：把未初始化的**公共符号**（旧式 tentative definition，如无初值的全局变量）收进 `.bss`。现代 GCC 默认用 `-fno-common`，但收旧代码时仍需要。
- `/DISCARD/`：一个特殊输出段，放在其中的输入节会被丢弃。

```ld
/DISCARD/ : { *(.comment) *(.note.GNU-stack) }
```

### 5.7 输出段数据命令

可以在输出段里直接写入数据：

| 命令 | 写入宽度 |
| --- | --- |
| `BYTE(expr)` | 1 字节 |
| `SHORT(expr)` | 2 字节 |
| `LONG(expr)` | 4 字节 |
| `QUAD(expr)` | 8 字节 |
| `SQUAD(expr)` | 8 字节（宿主机与目标均为 32 位时符号扩展） |
| `ASCIZ "str"` | 以 0 结尾的字符串 |

```ld
.vectors :
{
    QUAD(_start)      /* 向量表第一项 */
    LONG(0x12345678)
    ASCIZ "GeOS"
}
```

这些命令只能写在输出段内部，不能写在两个输出段之间。

### 5.8 填充

段的空洞（如对齐产生的间隙）可用填充模式填充。

- 整段填充：输出段末尾 `=fillexp`。
- 局部填充：段内 `FILL(expr)`，只影响其后的空洞。
- 两者同时使用时，`FILL` 命令优先于整段 `=fillexp`。

```ld
.text : { *(.text) } =0x90909090
```

填充规则要点：

- 若 `fillexp` 是简单的十六进制数（`0x...`，无 `K`/`M` 后缀），则**全部十六进制位都参与**，且前导零有效：`0x0090` → `00 90 00 90`。
- 上述"全部位参与"的特例只适用于裸 `0x...` 前缀形式；含运算符的表达式、`h/H`/`x/X` 后缀或 `$` 前缀的十六进制数仍按普通规则（低 4 字节、前导零不保留）。
- 其它表达式只取低 4 字节，不足则零扩展：`144` → `00 00 00 90`。
- 字节序总是**大端**（按模式顺序写入）。

### 5.9 输出段类型

输出段可带类型关键字（括号内）：

| 类型 | 含义 |
| --- | --- |
| `NOLOAD` | 不加载进内存（`.bss` 常用），运行时分配空间但文件中无内容 |
| `READONLY` | 标记为只读 |
| `DSECT` `COPY` `INFO` `OVERLAY` | 旧兼容类型，效果都是"不可分配（not allocatable）" |
| `TYPE = type` | 指定 ELF 节类型（如 `SHT_PROGBITS`、`SHT_NOBITS`） |

```ld
.bss (NOLOAD) : { *(.bss) *(COMMON) }
```

注意 `NOLOAD` 的 ELF 行为：运行时仍会分配空间（`.bss` 需要），只是文件里不占字节。

注意 `TYPE = type` 只在该输出节的内容**没有自带类型**时生效：若节内混有自带类型的输入节，链接器会沿用输入节的类型，`TYPE` 可能被忽略（例如给含 `*(.text*)` 的节指定 `SHT_NOBITS` 仍会得到 `PROGBITS`）。

### 5.10 VMA/LMA 与区域绑定

输出段的定位与布局属性（`ALIGN`/`SUBALIGN` 位于 `:` 与 `{` 之间，其余位于 `}` 之后）：

| 属性 | 作用 |
| --- | --- |
| `>region` | 指定 VMA 所在内存区域 |
| `AT>lma_region` | 指定 LMA 所在内存区域 |
| `AT(expr)` | 用表达式直接指定 LMA |
| `:phdr` | 把该段放进指定程序头 |
| `ALIGN(align)` | 强制输出段起始对齐 |
| `SUBALIGN(subalign)` | 强制段内输入节的对齐 |

典型 ROM 启动脚本：

```ld
SECTIONS
{
    .text : { *(.text) } > rom
    .data : { *(.data) } > ram AT> rom
    .bss  (NOLOAD) : { *(.bss) *(COMMON) } > ram
}
```

若未指定 `AT`，链接器有一套启发式规则决定 LMA：有显式 VMA 时 LMA=VMA；不可分配段 LMA=VMA；否则沿用同区域内上一段的 VMA-LMA 差值；都找不到就 LMA=VMA。

### 5.11 OVERLAY

`OVERLAY` 让多个段共享同一段运行时地址（分时复用），但各自有不同的 LMA，便于省 RAM：

```ld
OVERLAY 0x1000 : AT (0x8000)
{
    .ov1 { ov1.o(.text) }
    .ov2 { ov2.o(.text) }
}
```

`ov1` 与 `ov2` 的 VMA 都是 `0x1000`，但 LMA 依次排在 `0x8000` 之后。运行时由程序自行把需要的那份拷贝进来。不同 overlay 之间不应互相直接调用。

链接器还会为每个 overlay 节自动生成（仅在引用时才定义）`__load_start_<secname>` 与 `__load_stop_<secname>` 两个符号，供拷贝代码取 LMA 区间；节名中不合法的 C 标识符字符会被去掉。

注意：由于 overlay 内各节共享同一 VMA，部分 GNU ld 版本会对后续 overlay 节或其后被放置在较低 VMA 的节报 `warning: dot moved backwards before '...'`。这是 overlay 语义的正常现象，不影响链接结果，可忽略。

### 5.12 孤儿段

**孤儿段（orphan section）** 是输入里存在、但脚本未显式安排的节。链接器不会丢弃它们，而是：

- 若已有同名输出段，就追加到该段末尾；
- 否则新建同名输出段，并按其属性（代码/数据、可加载/不可加载）插入到合适位置，通常在同属性段之后；
- 找不到合适位置时放到文件末尾。

可用 `--orphan-handling=place|warn|error|discard` 控制行为。对地址敏感的裸机程序，建议把所有段都显式列出，或使用 `--orphan-handling=error` 尽早发现遗漏。

---

## 6. 位置计数器与符号赋值

### 6.1 位置计数器 `.`

特殊符号 `.`（读作 dot）是**当前位置计数器**。它只在 `SECTIONS` 内有意义：

- 在输出段之外，`.` 是当前的绝对位置计数器（在没有 `MEMORY`/地址约束时起点为 0）。
- 在输出段**内部**，`.` 是相对该输出段起点的偏移。

给 `.` 赋值会移动位置计数器，可用来制造空洞或对齐：

```ld
SECTIONS
{
    . = 0x40000000;      /* 设定后续段的起始地址 */
    .text : { *(.text) }
    . = ALIGN(0x1000);   /* 下一页边界 */
    .data : { *(.data) }
}
```

规则：**位置计数器不能向后移动**。段内后退会报错；段外后退若造成 LMA 重叠也会报错。

### 6.2 在段内定义符号

```ld
.text : {
    _text_start = .;
    *(.text)
    _text_end = .;
}
.bss : {
    __bss_start = .;
    *(.bss) *(COMMON)
    __bss_end = .;
}
```

这些符号是**全局符号**，C 代码里 `extern char __bss_start[];` 即可引用其地址。注意符号保存的是**地址**，不是变量内容。

### 6.3 赋值运算符

符号赋值支持 C 风格的复合运算符：

```ld
_end = .;
_stack_size = 0x1000;
_stack_top = _end + _stack_size;
__counter = 0;
__counter += 4;      /* 复合赋值要求符号已定义；也支持 -= *= /= <<= >>= &= |= ^= */
```

赋值以 `;` 结尾。在输出段内赋值的符号默认是**段相对**的，用 `ABSOLUTE()` 可强制为绝对值（见 §8.5）。

### 6.4 PROVIDE 系列

`PROVIDE` 只在符号**被引用且未被任何输入文件定义**时才定义它，非常适合提供可被覆盖的默认值：

```ld
PROVIDE(_stack_size = 0x4000);
```

- `PROVIDE(symbol = expr)`：条件定义。
- `PROVIDE_HIDDEN(symbol = expr)`：条件定义，且符号对外隐藏（不进入动态符号表）。

常见写法：

```ld
.bss : {
    PROVIDE(__bss_start = .);
    *(.bss) *(COMMON)
    PROVIDE(__bss_end = .);
}
```

注意：断言在最终布局阶段**之前**求值，因此若断言引用了段内 `PROVIDE` 的符号，而此时该符号尚未确定，断言会直接失败；唯一的例外是**只引用 `.` 的 `PROVIDE`**（如 `PROVIDE(bar = .)`），它可以被断言正确使用。非 dot 引用的 `PROVIDE` 需要时放到段外先求值（见 §6.6）。

### 6.5 HIDDEN

`HIDDEN(symbol = expr)` 定义符号但把它标记为隐藏（不导出给动态链接）：

```ld
HIDDEN(_internal_base = 0x1000);
```

### 6.6 ASSERT

`ASSERT(exp, message)` 在 `exp` 为 0 时让链接失败并打印 `message`，用于检查布局是否越界：

```ld
MEMORY { ram (rwx) : ORIGIN = 0x20000000, LENGTH = 64K }

SECTIONS
{
    /* ... */
    ASSERT(_end <= ORIGIN(ram) + LENGTH(ram), "RAM overflow!")
}
```

断言在最终链接阶段之前检查，因此涉及段内 `PROVIDE` 的表达式要留意求值时机：只引用 `.` 的 `PROVIDE` 可用，引用其它值的段内 `PROVIDE` 会使断言失败（§6.4）。

### 6.7 段外赋值与孤儿段的关系

段外的符号赋值会被链接器**归属到前一个输出段**，这会影响孤儿段的插入位置。例如：

```ld
SECTIONS
{
    start_of_text = .;
    .text : { *(.text) }
    end_of_text = .;

    start_of_data = .;        /* 被归属到 .text 之后 */
    .data : { *(.data) }
}
```

如果出现孤儿 `.rodata`，链接器会把它插到 `start_of_data` 与 `.data` 之间，使 `start_of_data` 指向 `.rodata` 而非 `.data`。在 `end_of_text` 与 `start_of_data` 之间写一句 `. = .;`，可把孤儿段"挡"在 `end_of_text` 之后、`start_of_data` 之前，从而让 `start_of_data` 正确指向 `.data`：

```ld
    end_of_text = .;
    . = .;                    /* 显式分组点 */
    start_of_data = .;
```

---

## 7. MEMORY 命令与内存区域

### 7.1 语法

`MEMORY` 声明目标上可用的内存区域：

```ld
MEMORY
{
    rom (rx)  : ORIGIN = 0x00000000, LENGTH = 256K
    ram (!rx) : ORIGIN = 0x40000000, LENGTH = 4M
}
```

区域名只在脚本内有效，与符号、文件名、节名互不冲突。多个 `MEMORY` 命令的内容等价于写在同一个里。

### 7.2 属性字符

区域名后的 `(attr)` 是可选属性，决定**未显式映射**的输入节该落到哪个区域：

| 字符 | 含义 |
| --- | --- |
| `R` | 只读节 |
| `W` | 可写节 |
| `X` | 可执行节 |
| `A` | 可分配节（allocatable） |
| `I` | 已初始化节 |
| `L` | 同 `I` |
| `!` | 反转其后属性的判断 |

例如 `RW!X` 表示"匹配有 R 或 W 属性、且不含 X 的节"。`!` 反转的是其后**所有**属性的判断，因此 `!rx` 表示"既非只读、也非可执行"（`!R` 且 `!X`），而不是"非（只读且可执行）"。

### 7.3 ORIGIN/LENGTH

- `ORIGIN` 可简写 `org`、`o`，是区域起始地址，必须是常量表达式，不能含符号。
- `LENGTH` 可简写 `len`、`l`，是区域大小，同样必须是常量。

表达式里用 `ORIGIN(region)` 与 `LENGTH(region)` 取用：

```ld
_stack_top = ORIGIN(ram) + LENGTH(ram);
```

### 7.4 区域绑定

输出段用 `>region` 指定 VMA 区域，用 `AT>region` 指定 LMA 区域：

```ld
SECTIONS
{
    .text : { *(.text) } > rom
    .data : { *(.data) } > ram AT> rom
}
```

链接器会按区域内下一个可用地址依次摆放，并检查是否溢出；溢出会报错，但**不会**自动挪动段来塞下。

### 7.5 REGION_ALIAS

`REGION_ALIAS(alias, region)` 给已有区域起别名，便于在不同芯片脚本间切换：

```ld
MEMORY
{
    rom (rx)  : ORIGIN = 0x08000000, LENGTH = 512K
    ram (rwx) : ORIGIN = 0x20000000, LENGTH = 128K
}

REGION_ALIAS("CODE_REGION", rom);
REGION_ALIAS("DATA_REGION", ram);
```

之后统一用 `CODE_REGION`、`DATA_REGION`，更换平台只需改这两行。

注意：`REGION_ALIAS` 必须写在定义该区域的 `MEMORY` 命令**之后**，否则链接器会报 ``memory region `rom' for alias `CODE_REGION' does not exist``。

---

## 8. 表达式与内建函数

### 8.1 常量与符号

- 整数：十进制 `255`、十六进制 `0xff`、八进制 `0377`。
- 后缀式写法：`255d`（十进制）、`0ffh`（十六进制）、`377o`（八进制）、`1010b`（二进制），后缀字母大小写均可。
- 量级后缀：`K`（1024）、`M`（1024²）。如 `256K`、`4M`。
- 注意：GNU ld **不支持** C 语言的 `0b1010` 前缀写法（实测报 syntax error），二进制必须用后缀 `1010b`。
- 符号：脚本中定义的符号、输入文件中的符号，以及 `.`、区域名（配合 `ORIGIN`/`LENGTH`）。

### 8.2 运算符与优先级

与 C 基本一致（高→低）：

| 优先级 | 运算符 |
| --- | --- |
| 1 | `!` `-` `~`（前缀） |
| 2 | `*` `/` `%` |
| 3 | `+` `-` |
| 4 | `>>` `<<` |
| 5 | `>` `<` `<=` `>=` |
| 6 | `==` `!=` |
| 7 | `&` |
| 8 | `^` |
| 9 | `\|` |
| 10 | `&&` |
| 11 | `\|\|` |
| 12 | `? :` |
| 13 | `+=` `-=` `*=` `/=` `<<=` `>>=` `&=` `\|=` `^=` |

### 8.3 求值大小与截断

所有表达式按**整数**求值。仅当宿主机与目标**都**是 32 位时按 32 位计算，否则按 64 位计算。注意在"宿主机与目标均为 32 位"的情况下，`QUAD` 会做零扩展、`SQUAD` 会做符号扩展。

### 8.4 内建函数

| 函数 | 作用 |
| --- | --- |
| `ABSOLUTE(exp)` | 返回绝对（非重定位）值，用于段内强制绝对符号 |
| `ADDR(section)` | 返回节的 VMA |
| `ALIGN(align)` / `ALIGN(exp, align)` | 把 `.` 或任意表达式向上对齐到 `align` |
| `ALIGNOF(section)` | 返回节的对齐（未分配则为 0） |
| `BLOCK(exp)` | `ALIGN` 的旧别名 |
| `DATA_SEGMENT_ALIGN(max, common)` | 数据段页对齐（用于 PIE/RELRO） |
| `DATA_SEGMENT_END(exp)` | 标记数据段结束 |
| `DATA_SEGMENT_RELRO_END(offset, exp)` | 标记 `PT_GNU_RELRO` 结束 |
| `DEFINED(symbol)` | 符号是否已定义，返回 0/1 |
| `LENGTH(region)` | 内存区域长度 |
| `LOADADDR(section)` | 返回节的 LMA |
| `LOG2CEIL(exp)` | 向上取以 2 为底的对数 |
| `MAX(a, b)` / `MIN(a, b)` | 最大/最小值 |
| `NEXT(exp)` | 下一个满足对齐的未分配地址 |
| `ORIGIN(region)` | 内存区域起始地址 |
| `SEGMENT_START(seg, default)` | 段的基址（受 `-T` 覆盖） |
| `SIZEOF(section)` | 节的大小 |
| `SIZEOF_HEADERS` | 输出文件头部大小 |

示例：

```ld
SECTIONS
{
    .text : { *(.text) }
    _text_start = ADDR(.text);
    _text_size  = SIZEOF(.text);
    _text_end   = .;
}
```

注意：`SIZEOF()` 这类返回纯数值的函数，如果赋给**输出段内部**的符号，符号会变成段相对，显示值被加上所在段基址（详见 §8.5）；`ADDR()`/`LOADADDR()` 返回的符号会归属到被引用的节，值正确。

`DEFINED` 常用于"有就用、没有就默认"：

```ld
_heap_start = DEFINED(_heap_start) ? _heap_start : _end;
```

### 8.5 表达式所在段（ABSOLUTE）

在输出段内给符号赋值，默认得到的是**段相对**值（符号的 `st_value` 是相对所属输出段的偏移），重定位时会加上段基址。若希望得到绝对符号，必须用 `ABSOLUTE()` 包裹整个表达式：

```ld
.output1 : {
    start = ABSOLUTE(.);   /* 绝对符号 */
    *(.text)
}
```

注意：`start = ABSOLUTE(.)` 与 `start = .` 在 `.output1` 内显示地址相同，但前者是绝对符号，后者是段相对符号，重定位行为不同。

`ADDR(section)` 与 `SIZEOF(section)` 的行为并不相同：`ADDR(.output1)` 返回的符号会**归属到 `.output1` 节**，显示地址正确；而 `SIZEOF(.output1)` 返回纯数值，赋给段内符号时会变成相对**当前所在节**，显示值被加上当前节基址（实测可能得到 `段基址 + 大小` 这种错误值）。因此这类数值需要时用 `ABSOLUTE()` 包裹，或把赋值放到所有输出段之外。

`LD_FEATURE("SANE_EXPR")` 可让绝对符号与数字在表达式中统一按数字处理；该特性默认**未开启**，需要时显式声明（见 §10.10）。

---

## 9. 程序头 PHDRS 与段映射

### 9.1 为什么需要 PHDRS

默认情况下链接器会根据节自动生成合理的程序头。但在需要精确控制段权限、共享页、RELRO 或构建自定义镜像时，可用 `PHDRS` 手动指定。**一旦脚本出现 `PHDRS`，链接器只生成这里列出的程序头，不再自动补充。**

### 9.2 语法与类型

```ld
PHDRS
{
    name type [FILEHDR] [PHDRS] [AT(address)] [FLAGS(flags)];
}
```

常用类型：

| 类型 | 值 | 含义 |
| --- | --- | --- |
| `PT_NULL` | 0 | 未使用 |
| `PT_LOAD` | 1 | 需要从文件加载的段 |
| `PT_DYNAMIC` | 2 | 动态链接信息 |
| `PT_INTERP` | 3 | 解释器路径（如 `/lib/ld-linux.so`） |
| `PT_NOTE` | 4 | 附加信息 |
| `PT_SHLIB` | 5 | 保留 |
| `PT_PHDR` | 6 | 程序头自身 |
| `PT_TLS` | 7 | 线程局部存储 |

`FILEHDR` 表示段中包含 ELF 文件头，`PHDRS` 表示段中包含程序头表。若 `PT_LOAD` 用了这两个关键字，则之前的所有 `PT_LOAD` 也必须用。

### 9.3 FLAGS 位

`FLAGS(flags)` 的数值是三个权限位的按位或：

| 位 | 值 | 权限 |
| --- | --- | --- |
| `PF_X` | 1 | 可执行 |
| `PF_W` | 2 | 可写 |
| `PF_R` | 4 | 可读 |

所以 `FLAGS(5)` = R+X（代码段），`FLAGS(6)` = R+W（数据段），`FLAGS(7)` = R+W+X（可读写执行）。

### 9.4 与 SECTIONS 的配合

在 `SECTIONS` 中用 `:phdr` 把输出段放进对应程序头：

```ld
PHDRS
{
    text PT_LOAD FLAGS(5);   /* R-X */
    data PT_LOAD FLAGS(6);   /* RW- */
}

SECTIONS
{
    .text : { *(.text) } :text
    .rodata : { *(.rodata) }           /* 未写 :phdr，沿用上一个段 :text */
    .data : { *(.data) } :data
    .bss (NOLOAD) : { *(.bss) } :data
}
```

一个段可以放进多个程序头（重复写 `:phdr`）。用 `:NONE` 可把节排除在所有段之外。

### 9.5 默认行为

不写 `PHDRS` 时，链接器按节的属性与相邻关系自动合并成若干 `PT_LOAD`，并可能生成 `PT_GNU_STACK`、`PT_GNU_RELRO`、`PT_DYNAMIC` 等。可用 `readelf -l` 查看结果。

---

## 10. 其他顶层命令

### 10.1 ENTRY

`ENTRY(symbol)` 指定程序入口符号，等价于命令行 `-e symbol`：

```ld
ENTRY(_start)
```

未指定时，链接器会按目标惯例猜测（如 `_start`、`start`），或使用 `.text` 起始地址。

### 10.2 OUTPUT_FORMAT / TARGET / OUTPUT_ARCH

```ld
OUTPUT_FORMAT("elf64-littleaarch64")   /* 输出 BFD 格式，等价 --oformat */
OUTPUT_FORMAT(default, big, little)    /* 按 -EB/-EL 选择 */
OUTPUT_ARCH(aarch64)                    /* 输出机器架构 */
TARGET(elf64-littleaarch64)             /* 读取输入文件时的 BFD 格式，等价 -b */
```

- `OUTPUT_FORMAT` 指定**输出**格式，命令行 `--oformat` 优先。
- `TARGET` 指定**读取输入**的格式，影响后续 `INPUT`/`GROUP`；若未用 `OUTPUT_FORMAT`，最后一个 `TARGET` 也决定输出格式。

### 10.3 OUTPUT / SEARCH_DIR

```ld
OUTPUT("app.elf")              /* 等价 -o，命令行优先 */
SEARCH_DIR("/usr/lib");        /* 追加库搜索路径，等价 -L */
```

### 10.4 INPUT / GROUP / STARTUP / LIB / AS_NEEDED

```ld
INPUT(start.o main.o)          /* 等价把这些文件放到命令行 */
GROUP(libc.a libm.a)           /* 归档组，反复搜索直到无新未定义引用 */
STARTUP(crt0.o)                /* 作为第一个输入文件 */
LIB(obj.o)                     /* 当作归档成员处理 */
AS_NEEDED(libfoo.so)           /* 仅在实际需要时才加入（INPUT/GROUP 内） */
```

`INPUT(-lfoo)` 等价于命令行 `-lfoo`：在库搜索路径中按规则查找（通常优先 `libfoo.so`，其次 `libfoo.a`）。

### 10.5 INCLUDE

```ld
INCLUDE common.ld
```

在当前目录及 `-L` 指定的目录中查找并包含另一个脚本，最多嵌套 10 层。

### 10.6 EXTERN 与 COMMON 相关

| 命令 | 作用 |
| --- | --- |
| `EXTERN(sym...)` | 强制 `sym` 作为未定义符号出现在输出中，等价 `-u` |
| `FORCE_COMMON_ALLOCATION` | 即使 `-r` 也为公共符号分配空间，等价 `-d` |
| `INHIBIT_COMMON_ALLOCATION` | 即使非 `-r` 也不为公共符号分配地址，等价 `--no-define-common` |
| `FORCE_GROUP_ALLOCATION` | 把节组成员当普通输入节处理，等价 `--force-group-allocation` |

### 10.7 NOCROSSREFS

`NOCROSSREFS(sections...)` 禁止所列输出段之间互相引用（如 overlay 场景），发现交叉引用即报错。`NOCROSSREFS_TO(to, from...)` 只禁止从 `from` 指向 `to` 的引用。注意参数是**输出段名**。

### 10.8 VERSION

共享库用 `VERSION` 给符号打版本标签：

```ld
VERSION {
    { global: foo; bar; local: *; };
}
```

### 10.9 INSERT

`INSERT [AFTER|BEFORE] output_section` 通常配合 `-T` 用于**在默认脚本基础上增补**内容（含 `INSERT` 的 `-T` 脚本不再整体替换默认脚本）。带 `INSERT` 的脚本应放在命令行最前面：

```ld
SECTIONS
{
    OVERLAY : { .ov1 { ov1.o(.text) } .ov2 { ov2.o(.text) } }
}
INSERT AFTER .text;
```

### 10.10 LD_FEATURE

`LD_FEATURE("SANE_EXPR")` 让脚本中的绝对符号与数字在表达式中统一按数字处理，避免旧式"符号带段"带来的歧义。该特性默认**未开启**，需要时显式写 `LD_FEATURE("SANE_EXPR")`。

---

## 11. 常见段名与工具链约定

### 11.1 代码 / 只读 / 数据 / BSS

| 节 | 内容 | 典型属性 |
| --- | --- | --- |
| `.text` | 机器指令 | 可执行、只读 |
| `.rodata` | 只读常量、字符串 | 只读 |
| `.data` | 已初始化全局/静态变量 | 可读写，文件中有初值 |
| `.bss` | 未初始化/零初始化变量 | 可读写，文件中无内容（NOLOAD） |
| `.data.rel.ro` | 重定位后只读的数据 | 只读（动态链接） |

开启 `-ffunction-sections` 后，每个函数会生成 `.text.funcname` 子节；字符串字面量则被 GCC 合并到 `.rodata.str1.1` 这类子节。脚本里常用 `*(.text .text.*)`、`*(.rodata .rodata.*)` 一并收集。

### 11.2 初始化与析构数组

| 节 | 用途 |
| --- | --- |
| `.init_array` | C/C++ 构造函数指针数组 |
| `.fini_array` | 析构函数指针数组 |
| `.preinit_array` | 更早的初始化数组 |
| `.ctors` / `.dtors` | 旧式构造/析构（已弃用） |

GCC 的 `__attribute__((constructor))` 产生无后缀的 `.init_array`；带优先级时（`__attribute__((constructor(N)))` 或 `init_priority(N)`）产生 `.init_array.NNNNN`。脚本中常用：

```ld
.init_array :
{
    PROVIDE_HIDDEN(__init_array_start = .);
    KEEP(*(SORT_BY_INIT_PRIORITY(.init_array.*)))
    KEEP(*(.init_array))
    PROVIDE_HIDDEN(__init_array_end = .);
}
```

### 11.3 C++ / 异常相关

| 节 | 用途 |
| --- | --- |
| `.eh_frame` / `.eh_frame_hdr` | 异常展开表（AArch64/x86-64 等） |
| `.gcc_except_table` | 异常处理表 |
| `.ARM.exidx` / `.ARM.extab` | 32 位 ARM（AArch32，EHABI）的异常索引/表；AArch64 不产生，改用 `.eh_frame` |

### 11.4 动态链接相关

| 节 | 用途 |
| --- | --- |
| `.interp` | 动态加载器路径 |
| `.dynamic` | 动态链接信息 |
| `.dynsym` / `.dynstr` | 动态符号表/字符串表 |
| `.hash` / `.gnu.hash` | 符号哈希表 |
| `.rela.dyn` / `.rela.plt` | 重定位表 |
| `.plt` | 过程链接表 |
| `.got` / `.got.plt` | 全局偏移表 |

### 11.5 TLS

| 节 | 用途 |
| --- | --- |
| `.tdata` | 已初始化的线程局部存储 |
| `.tbss` | 未初始化的线程局部存储（NOLOAD） |

### 11.6 调试与注释

`.debug_*`、`.comment`、`.note.*`、`.symtab`、`.strtab` 通常不加载进内存。裸机脚本常把它们丢进 `/DISCARD/`。

### 11.7 ARM 专有段

以下段是 **32 位 ARM（AArch32）** 工具链专有；AArch64 工具链用 `.eh_frame` 表达异常展开信息，不产生 `.ARM.exidx`/`.ARM.extab`。AArch32 裸机脚本一般显式处理：

```ld
.ARM.exidx : { __exidx_start = .; *(.ARM.exidx*) __exidx_end = .; }
.ARM.attributes 0 : { *(.ARM.attributes) }
```

### 11.8 GCC 与 -ffunction-sections

| 编译选项 | 效果 |
| --- | --- |
| `-ffunction-sections` | 每个函数一个 `.text.funcname` 节 |
| `-fdata-sections` | 每个数据一个 `.data.name` / `.bss.name` 节 |
| `-fno-common` | 不生成 COMMON 符号（现代默认） |

这些选项与 `--gc-sections` 配合可显著减小体积，但要求脚本用通配符收集子节（`*(.text.*)`），否则子节会变成孤儿段。

---

## 12. 综合示例

### 12.1 裸机 ARM64（QEMU virt）

```ld
/* 裸机 ARM64：加载到 RAM，使用位置相关代码 */
ENTRY(_start)

SECTIONS
{
    . = 0x40000000;

    .text : {
        KEEP(*(.text.boot))      /* 启动代码排最前 */
        *(.text .text.*)
    }

    .rodata : ALIGN(8) {
        *(.rodata .rodata.*)
    }

    .data : ALIGN(8) {
        *(.data .data.*)
    }

    .bss (NOLOAD) : ALIGN(16) {
        __bss_start = .;
        *(.bss .bss.*)
        *(COMMON)
        . = ALIGN(16);
        __bss_end = .;
        . = . + 0x10000;         /* 64KB 内核栈，不计入 BSS 清零范围 */
        __stack_top = .;
    }

    _end = .;
}
```

要点：

- `.text.boot` 写在 `*(.text .text.*)` 之前，决定它排在镜像最前；`KEEP` 只负责防止它被 `--gc-sections` 回收。入口即镜像首字节。
- `.bss` 用 `NOLOAD`，文件里不占空间。
- 栈放在 `__bss_end` 之后，`__stack_top` 供 `sp` 初始化；这样按 `[__bss_start, __bss_end)` 清零 BSS 不会误清内核栈。
- `ALIGN(8)` / `ALIGN(16)` 满足 ABI 对齐要求。

> 注意：该脚本把代码与数据放进同一个 `PT_LOAD`，链接时会报 `warning: ... has a LOAD segment with RWX permissions`。裸机场景可忽略；用户态或安全敏感场景应像 §12.4 那样用 `PHDRS` 把只读可执行段与可读写段分开。

### 12.2 带 ROM/RAM 的嵌入式（.data 搬运）

```ld
ENTRY(_start)

MEMORY
{
    rom (rx)  : ORIGIN = 0x08000000, LENGTH = 512K
    ram (rwx) : ORIGIN = 0x20000000, LENGTH = 128K
}

SECTIONS
{
    .text : { *(.text .text.*) } > rom
    .rodata : { *(.rodata .rodata.*) } > rom

    .data : {
        _data_start = .;
        *(.data .data.*)
        _data_end = .;
    } > ram AT> rom
    _data_load = LOADADDR(.data);      /* .data 初值在 ROM 中的地址 */

    .bss (NOLOAD) : {
        __bss_start = .;
        *(.bss .bss.*) *(COMMON)
        __bss_end = .;
    } > ram

    _end = .;
    ASSERT(_end <= ORIGIN(ram) + LENGTH(ram), "RAM overflow")
}
```

启动代码据此搬运：

```c
extern char _data_start, _data_end, _data_load;
extern char __bss_start, __bss_end;

void copy_data(void)
{
    char *src = &_data_load;
    for (char *dst = &_data_start; dst < &_data_end; )
        *dst++ = *src++;
    for (char *dst = &__bss_start; dst < &__bss_end; )
        *dst++ = 0;
}
```

### 12.3 x86_64 用户态（概念）

Linux 用户态程序通常直接用默认脚本。下面是一个**简化教学版**，展示典型布局：

```ld
ENTRY(_start)

PHDRS
{
    text PT_LOAD FLAGS(5);   /* R-X */
    data PT_LOAD FLAGS(6);   /* RW- */
}

SECTIONS
{
    . = 0x400000;
    .text : { *(.text .text.*) } :text
    .rodata : { *(.rodata .rodata.*) } :text
    .data : { *(.data .data.*) } :data
    .bss (NOLOAD) : { *(.bss .bss.*) *(COMMON) } :data
}
```

真实系统程序还需处理 `.init_array`、`.dynamic`、`.got`、`.plt`、`.eh_frame` 等，建议在默认脚本基础上增补而非完全重写。

### 12.4 使用 PHDRS 控制段权限

```ld
PHDRS
{
    headers PT_PHDR PHDRS;
    text    PT_LOAD FILEHDR PHDRS FLAGS(5);
    data    PT_LOAD FLAGS(6);
}

SECTIONS
{
    . = SIZEOF_HEADERS;
    .text : { *(.text) } :text
    .data : { *(.data) } :data
}
```

把只读代码与可写数据放进不同 `PT_LOAD`，可让加载器按页设置权限（W^X）。

---

## 13. 调试与诊断

### 13.1 打印默认脚本

```sh
ld --verbose
```

### 13.2 map 文件

```sh
gcc -Wl,-Map=app.map -o app.elf *.o
```

map 文件记录：每个输出段的地址与大小、每个输入节归属到哪个输出段、符号的最终地址、被丢弃的节、以及内存区域占用情况。定位"某符号地址不对""某段没进去"的首选工具。

### 13.3 查看结果

| 命令 | 用途 |
| --- | --- |
| `readelf -S app.elf` | 查看节表（地址、大小、标志） |
| `readelf -l app.elf` | 查看程序头（段、权限） |
| `readelf -s app.elf` | 查看符号表 |
| `objdump -h app.elf` | 节的摘要（类似 `readelf -S`） |
| `objdump -d app.elf` | 反汇编 |
| `nm -n app.elf` | 按地址排序列出符号 |
| `size app.elf` | text/data/bss 大小汇总 |
| `readelf -r app.elf` | 查看重定位项 |

### 13.4 常见链接错误

| 报错 | 原因 |
| --- | --- |
| ``undefined reference to `x'`` | 符号未定义，或库顺序不对 |
| ``section `.text' will not fit in region `ram'`` | 区域溢出 |
| ``region `ram' overflowed by N bytes`` | 同上 |
| `cannot move location counter backwards` | 位置计数器回退 |
| `error: no memory region specified for ...` | 孤儿段无处安放 |
| `not enough room for program headers` | 用了 `SIZEOF_HEADERS` 但段头放不下 |
| `relocation truncated to fit` | 重定位超出指令寻址范围 |

> 上表引号按 GNU ld 实际输出书写：名称用反引号开头、单引号结尾。

### 13.5 --gc-sections 与 KEEP

排查"某个函数/构造函数没执行"：

1. 确认链接时是否用了 `--gc-sections`；
2. 用 `nm` 看符号是否还在输出里；
3. 若被删，用 `KEEP` 包住对应输入节；
4. 确认编译时开了 `-ffunction-sections -fdata-sections`，否则无法按函数粒度回收。

### 13.6 内存占用检查

```sh
size app.elf
arm-none-eabi-size app.elf
```

配合 `ASSERT` 在链接期自动检查 RAM 是否溢出，比运行时才发现更可靠。

---

## 14. 常见陷阱

### 14.1 .data 的 VMA/LMA 混淆

误以为 `.data` 的初值就在 RAM 里，忘记启动代码搬运。症状：全局变量的初值是随机值。检查 `LOADADDR(.data)` 是否在 ROM 区域，确认启动代码做了拷贝。

### 14.2 忘记 KEEP 导致 init_array 被回收

`--gc-sections` 会删掉"没人引用"的 `.init_array`、`.eh_frame`、`.gcc_except_table` 等节，导致构造函数静默不执行、C++ 异常无法展开。给 `.init_array`、`.fini_array`、`.eh_frame`、向量表等加 `KEEP`。

### 14.3 位置计数器回退

段内 `.` 只能前进，不能赋值到比当前更小的位置，否则报 `cannot move location counter backwards`：

```ld
.output : {
    file1(.text)
    . = . + 1000;     /* 预留 1000 字节空洞，合法 */
    file2(.text)
    . = 0x10;         /* 若此时已越过 0x10，则后退报错 */
}
```

注意 `. = . + 1000;` 只是预留空洞；即使后续数据超过 1000 字节，也只是继续向前延伸，并不会报错。真正触发错误的是把 `.` 赋成比当前位置更小的值（如 `. = . - 8;`）。

### 14.4 通配符顺序

`*(.data)` 写在 `data.o(.data)` 之前会让后者永远不生效。特定文件/节要放在通用通配符之前。

### 14.5 对齐与填充

未考虑对齐会在段间产生空洞，且空洞的填充内容取决于 `=fillexp` 或 `FILL`。若 `fillexp` 用普通十进制表达式，只有低 4 字节有效且零扩展；只有裸 `0x...` 前缀形式（无 `K`/`M` 后缀）才全部位有效，含运算符的表达式以及 `h`/`x` 后缀或 `$` 前缀仍按普通规则（低 4 字节、前导零不保留）。需要精确控制时用裸 `0x` 形式。

### 14.6 未包含的段成为孤儿

脚本没写到的段不会消失（除非 `/DISCARD/`），而是被链接器按属性插到某处，可能破坏精心安排的内存布局。地址敏感场景应显式列出所有段，或用 `--orphan-handling=error`。

### 14.7 输出段重叠

两个输出段被指定了重叠的 VMA，链接器会报错或产生不可预期的行为。用 map 文件核对各段地址范围。

### 14.8 .bss 使用 NOLOAD

输出节的类型通常由输入节推导：纯 `.bss`（含 `COMMON`）的输出节即使不写 `(NOLOAD)`，一般也会是 `NOBITS`，不占文件空间。但若该输出节混入了已初始化（`PROGBITS`）的输入节，就会变成 `PROGBITS` 而把整段写进文件。为明确语义、避免混入并兼容不同链接器/输出格式，裸机脚本仍应给 `.bss` 显式加 `(NOLOAD)`。

### 14.9 COMMON 符号

旧代码的未初始化全局变量是 COMMON 符号，不放进 `*(COMMON)` 就会变成孤儿或丢失。现代 GCC 默认 `-fno-common`，新代码一般无此问题。

### 14.10 符号类型与 ABSOLUTE

段内符号默认是段相对的，某些场景（如被 C 代码当整数常量使用）需要 `ABSOLUTE()`。若符号值莫名其妙多了个段基址，检查是否漏了 `ABSOLUTE`。

### 14.11 -ffunction-sections 未开导致 --gc-sections 无效

`--gc-sections` 只能删除整个输入节。若没开 `-ffunction-sections`，一个 `.text` 里包含所有函数，无法按函数回收，体积优化失效。

### 14.12 动态链接脚本修改需谨慎

用户态程序的默认脚本包含大量动态链接所需节。完全重写容易漏掉 `.dynamic`、`.got`、`.plt`、`.rela.*` 等，导致程序无法启动。优先用 `-T` + `INSERT` 增补。

### 14.13 lld 兼容性

LLVM lld 不支持部分 GNU 命令（如某些 `DATA_SEGMENT_*`、`INSERT` 细节）。跨链接器构建时先确认脚本用到的命令在目标链接器上可用。

---

## 15. 附录：速查表

### 15.1 顶层命令

| 命令 | 作用 |
| --- | --- |
| `ENTRY(sym)` | 入口符号 |
| `OUTPUT_FORMAT(fmt)` | 输出 BFD 格式 |
| `OUTPUT_ARCH(arch)` | 输出架构 |
| `TARGET(fmt)` | 输入 BFD 格式 |
| `OUTPUT(file)` | 输出文件名 |
| `SEARCH_DIR(path)` | 库搜索路径 |
| `INPUT(files)` | 加入输入文件 |
| `GROUP(files)` | 归档组 |
| `STARTUP(file)` | 首个输入文件 |
| `INCLUDE(file)` | 包含脚本 |
| `MEMORY { ... }` | 内存区域 |
| `SECTIONS { ... }` | 段布局 |
| `PHDRS { ... }` | 程序头 |
| `VERSION { ... }` | 符号版本 |
| `ASSERT(e, msg)` | 断言 |
| `EXTERN(syms)` | 强制未定义符号 |
| `NOCROSSREFS(sects)` | 禁止交叉引用 |
| `INSERT AFTER sect` | 插入到默认脚本 |
| `REGION_ALIAS(a, r)` | 区域别名 |
| `LD_FEATURE(str)` | 链接器特性开关 |

### 15.2 内建函数

`ABSOLUTE` `ADDR` `ALIGN` `ALIGNOF` `BLOCK` `DATA_SEGMENT_ALIGN` `DATA_SEGMENT_END` `DATA_SEGMENT_RELRO_END` `DEFINED` `LENGTH` `LOADADDR` `LOG2CEIL` `MAX` `MIN` `NEXT` `ORIGIN` `SEGMENT_START` `SIZEOF` `SIZEOF_HEADERS`

### 15.3 输出段属性

`address` `(NOLOAD)` `(READONLY)` `(TYPE=...)` `AT(expr)` `AT>region` `ALIGN(n)` `SUBALIGN(n)` `>region` `:phdr` `=fillexp`

### 15.4 MEMORY 属性

`R`（只读）`W`（可写）`X`（可执行）`A`（可分配）`I`/`L`（已初始化）`!`（反转）

### 15.5 常用命令行选项

`-T` `-dT` `-e` `-o` `-Map` `-Ttext` `-Tdata` `-Tbss` `-r` `-s` `-S` `-L` `-l` `-u` `-b` `--oformat` `--gc-sections` `--print-memory-usage` `--orphan-handling` `--sort-section` `--defsym` `--verbose`

### 15.6 快速诊断清单

1. 入口不对 → `ENTRY` 或 `-e` 未指定，或 `_start` 没排在最前。
2. 全局变量初值错 → `.data` 的 LMA/VMA 未分离，或启动代码没搬。
3. 构造函数不执行 → `.init_array` 被 `--gc-sections` 回收，加 `KEEP`。
4. 镜像体积异常大 → `.bss` 混入已初始化数据、或未用 `(NOLOAD)` 而被当作 `PROGBITS` 写入文件。
5. 段地址漂移 → 孤儿段被自动插入，显式列出所有段。
6. 链接报区域溢出 → 增大 `LENGTH` 或裁剪内容，用 `ASSERT` 提前暴露。
7. 符号地址多出段基址 → 段内符号默认段相对，需要 `ABSOLUTE()`。
8. 某文件的数据没进 → 被更早的 `*(...)` 通配符吃掉，调整顺序。

---

## 16. 参考

- GNU ld 官方手册：<https://sourceware.org/binutils/docs/ld/>
- ELF 规范（System V ABI）：<https://refspecs.linuxfoundation.org/elf/gabi4+/contents.html>
- *Linkers and Loaders*（John R. Levine）
- GCC 手册：`-ffunction-sections`、`-fdata-sections`、`__attribute__((section(...)))`
