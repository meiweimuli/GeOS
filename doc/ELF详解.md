# ELF 完全指南

> 本文是纯知识性文档，与任何具体项目无关，系统讲解 ELF（Executable and Linkable Format，可执行与可链接格式）的格式、字段、链接与加载机制、工具链用法、安全特性与常见陷阱。
> 阅读前提：了解 C 语言、汇编基础、链接器与操作系统加载进程的基本概念。文中示例使用 64 位小端 ELF；32 位与大小端差异会在相应位置单独说明。
> 文中 `readelf` 输出均以 GNU Binutils 的 `readelf` 为准，交叉工具链前缀（如 `aarch64-elf-`）不影响输出格式。

---

## 目录

1. [ELF 概述](#1-elf-概述)
2. [文件总体布局](#2-文件总体布局)
3. [基础数据类型与字节序](#3-基础数据类型与字节序)
4. [ELF 头（ELF Header）](#4-elf-头elf-header)
5. [节头表（Section Header Table）](#5-节头表section-header-table)
6. [节（Sections）详解](#6-节sections详解)
7. [符号表（Symbol Table）](#7-符号表symbol-table)
8. [字符串表（String Table）](#8-字符串表string-table)
9. [重定位（Relocation）](#9-重定位relocation)
10. [程序头（Program Header）与段](#10-程序头program-header与段)
11. [动态链接](#11-动态链接)
12. [可重定位文件与静态链接](#12-可重定位文件与静态链接)
13. [可执行文件与位置无关代码](#13-可执行文件与位置无关代码)
14. [线程局部存储（TLS）](#14-线程局部存储tls)
15. [特殊机制与扩展](#15-特殊机制与扩展)
16. [工具链实操](#16-工具链实操)
17. [安全与加固](#17-安全与加固)
18. [常见陷阱](#18-常见陷阱)
19. [附录：速查表](#19-附录速查表)
20. [参考](#20-参考)

---

## 1. ELF 概述

### 1.1 ELF 是什么

ELF 是一种**目标文件格式**，用来描述：

- **可重定位目标文件**（`.o`、`.a` 成员）：编译产物，地址尚未确定，带有重定位信息，等待链接器处理。
- **可执行文件**：地址与入口已确定，可直接被操作系统加载执行。
- **共享对象**（`.so`）：位置无关，可在运行时被动态链接器映射进进程。
- **核心转储**（core dump）：进程崩溃时由内核写出的内存镜像，供调试器分析。

ELF 由 UNIX System V 的 ABI 演化而来，现已成为 Linux、BSD、Solaris 以及大量嵌入式/裸机工具链的事实标准。Windows 用 PE/COFF，macOS 用 Mach-O，它们与 ELF 解决的问题相同但格式不同。

### 1.2 四种文件类型

`e_type` 字段决定文件类型：

| 值 | 名称 | 含义 |
| --- | --- | --- |
| 0 | `ET_NONE` | 无类型（很少见） |
| 1 | `ET_REL` | 可重定位文件，如 `.o` |
| 2 | `ET_EXEC` | 可执行文件，地址固定 |
| 3 | `ET_DYN` | 共享对象或 PIE 可执行文件，位置无关 |
| 4 | `ET_CORE` | 核心转储 |

`file` 命令能一眼分辨：

```console
$ file demo.o demo.elf libdemo.so
demo.o:     ELF 64-bit LSB relocatable, ARM aarch64, version 1 (SYSV), not stripped
demo.elf:   ELF 64-bit LSB executable, ARM aarch64, version 1 (SYSV), statically linked, not stripped
libdemo.so: ELF 64-bit LSB shared object, ARM aarch64, version 1 (SYSV), dynamically linked, not stripped
```

### 1.3 两种视图：链接视图与执行视图

同一个 ELF 文件可以从两个角度理解：

- **链接视图（linking view）**：以**节（section）**为单位，关心符号、重定位、调试信息。由**节头表**描述。链接器使用这个视图。
- **执行视图（execution view）**：以**段（segment）**为单位，关心权限、地址、内存大小。由**程序头表**描述。加载器使用这个视图。

可重定位文件只有节头表；可执行文件与共享对象两者都有；核心转储只有程序头表。链接器把多个输入文件的节合并成输出文件的节，再把节按属性打包成段。

### 1.4 相关标准

- **System V ABI / gABI**：通用部分，定义头、节、符号、重定位的通用框架。
- **处理器补充（psABI）**：如 *ELF for the ARM 64-bit Architecture (AArch64)*、*x86-64 psABI*，定义机器码、重定位编号、调用约定。
- **Linux Standard Base（LSB）**：在 gABI 之上规定 `.init_array`、`DT_*` 等具体约定。

---

## 2. 文件总体布局

### 2.1 64 位总体结构

一个典型 ELF 文件由若干块组成，块之间可以有填充：

```
+---------------------------+ 偏移 0
|        ELF Header         |  固定，64 字节（ELF64）
+---------------------------+
|      Program Headers      |  可选；e_phoff 指向，共 e_phnum 项
|        （段表）            |
+---------------------------+
|                           |
|       Section 数据         |  各节内容（.text/.data/.rodata...）
|                           |
+---------------------------+
|      Section Headers      |  可选；e_shoff 指向，共 e_shnum 项
|        （节表）            |
+---------------------------+
|       Section 名称表       |  .shstrtab，被节头引用
+---------------------------+
```

关键点：

- **ELF 头永远在偏移 0**，且自带魔数，因此加载器可以可靠识别。
- 程序头表、节头表、各节数据可以按任意顺序排列，靠头里的偏移字段定位。不要假设 `.text` 一定紧跟 ELF 头。
- 文件里每个字节最多被一个节"拥有"；节头表、节名表本身也可以被看作节。

### 2.2 32 位与 64 位的差异

| 项目 | ELF32 | ELF64 |
| --- | --- | --- |
| ELF 头大小 | 52 字节 | 64 字节 |
| 程序头项大小 | 32 字节 | 56 字节 |
| 节头项大小 | 40 字节 | 64 字节 |
| 符号项大小 | 16 字节 | 24 字节 |
| 地址/偏移宽度 | 4 字节 | 8 字节 |
| `e_ident[4]` | 1（`ELFCLASS32`） | 2（`ELFCLASS64`） |

同名结构体在两种位宽下字段顺序基本一致，但字段宽度不同；C 代码通常用 `Elf32_Ehdr` / `Elf64_Ehdr` 两套定义区分。

### 2.3 一个真实可重定位文件的节表

```console
$ aarch64-elf-readelf -S demo.o
There are 9 section headers, starting at offset 0x320:

Section Headers:
  [Nr] Name              Type             Address           Offset
       Size              EntSize          Flags  Link  Info  Align
  [ 0]                   NULL             0000000000000000  00000000
       0000000000000000  0000000000000000           0     0     0
  [ 1] .text             PROGBITS         0000000000000000  00000040
       0000000000000068  0000000000000000  AX       0     0     4
  [ 2] .rela.text        RELA             0000000000000000  00000238
       00000000000000a8  0000000000000018   I       6     1     8
  [ 3] .data             PROGBITS         0000000000000000  000000a8
       0000000000000008  0000000000000000  WA       0     0     4
  [ 4] .bss              NOBITS           0000000000000000  000000b0
       0000000000000004  0000000000000000  WA       0     0     4
  [ 5] .comment          PROGBITS         0000000000000000  000000b0
       0000000000000013  0000000000000001  MS       0     0     1
  [ 6] .symtab           SYMTAB           0000000000000000  000000c8
       0000000000000150  0000000000000018           7    10     8
  [ 7] .strtab           STRTAB           0000000000000000  00000218
       000000000000001f  0000000000000000           0     0     1
  [ 8] .shstrtab         STRTAB           0000000000000000  000002e0
       000000000000003a  0000000000000000           0     0     1
```

可重定位文件里所有节的 `Address` 都是 0：地址尚未分配。链接后才会有真实虚拟地址。

---

## 3. 基础数据类型与字节序

### 3.1 规范定义的类型

gABI 用固定宽度类型描述字段，避免平台差异：

| 类型 | 宽度 | 说明 |
| --- | --- | --- |
| `Elf32_Addr` / `Elf64_Addr` | 4 / 8 | 虚拟地址 |
| `Elf32_Off` / `Elf64_Off` | 4 / 8 | 文件偏移 |
| `Elf32_Half` / `Elf64_Half` | 2 / 2 | 无符号中整数 |
| `Elf32_Word` / `Elf64_Word` | 4 / 4 | 无符号字 |
| `Elf32_Sword` / `Elf64_Sword` | 4 / 4 | 有符号字 |
| `Elf32_Xword` / `Elf64_Xword` | — / 8 | 无符号长字 |
| `Elf32_Sxword` / `Elf64_Sxword` | — / 8 | 有符号长字 |

### 3.2 字节序

`e_ident[EI_DATA]` 表明多字节字段的字节序：

- `ELFDATA2LSB`（1）：小端（little-endian）。x86、AArch64 常见。
- `ELFDATA2MSB`（2）：大端（big-endian）。部分 MIPS、PowerPC、ARM BE 模式。

解析时必须先读 `e_ident`，再按字节序解释后续所有字段。混用会得到荒谬的值。例如 `0x0068` 在小端文件里的字节序列是 `68 00`，大端则是 `00 68`。

### 3.3 对齐

ELF 要求字段按自然边界对齐：8 字节字段放在 8 的倍数偏移。头结构在文件中天然对齐，所以直接按结构体读取是安全的（前提是位宽、字节序一致，且用 `packed` 或确认无填充）。用 C 结构体映射时，建议用 `_Static_assert(sizeof(Elf64_Ehdr) == 64, "")` 之类的断言做保护。

---

## 4. ELF 头（ELF Header）

### 4.1 e_ident 的 16 个字节

`e_ident` 是文件的"身份证"，固定 16 字节：

| 索引 | 名称 | 值/含义 |
| --- | --- | --- |
| 0–3 | `EI_MAG0..3` | `0x7f 'E' 'L' 'F'` |
| 4 | `EI_CLASS` | 1=`ELFCLASS32`，2=`ELFCLASS64` |
| 5 | `EI_DATA` | 1=`ELFDATA2LSB`，2=`ELFDATA2MSB` |
| 6 | `EI_VERSION` | 1=`EV_CURRENT` |
| 7 | `EI_OSABI` | 操作系统/ABI 标识，见下表 |
| 8 | `EI_ABIVERSION` | ABI 版本，通常 0 |
| 9–15 | `EI_PAD` | 填充，应为 0 |

常见 `EI_OSABI` 值：

| 值 | 名称 | 含义 |
| --- | --- | --- |
| 0 | `ELFOSABI_NONE` / `SYSV` | UNIX System V |
| 1 | `ELFOSABI_HPUX` | HP-UX |
| 2 | `ELFOSABI_NETBSD` | NetBSD |
| 3 | `ELFOSABI_GNU` / `LINUX` | GNU/Linux |
| 6 | `ELFOSABI_SOLARIS` | Solaris |
| 9 | `ELFOSABI_FREEBSD` | FreeBSD |
| 12 | `ELFOSABI_OPENBSD` | OpenBSD |
| 64 | `ELFOSABI_ARM_AEABI` | ARM EABI |
| 97 | `ELFOSABI_ARM` | ARM 旧 ABI |
| 255 | `ELFOSABI_STANDALONE` | 独立（嵌入式） |

`0x7f` 是 ASCII 的 DEL 控制字符，不可打印，被刻意选作"防误判"哨兵：纯文本文件、脚本都不会以这四字节开头。

### 4.2 64 位 ELF 头字段

| 偏移 | 大小 | 字段 | 说明 |
| --- | --- | --- | --- |
| 0 | 16 | `e_ident` | 见上 |
| 16 | 2 | `e_type` | 文件类型（`ET_*`） |
| 18 | 2 | `e_machine` | 目标架构（`EM_*`） |
| 20 | 4 | `e_version` | 版本，恒为 1 |
| 24 | 8 | `e_entry` | 程序入口虚拟地址 |
| 32 | 8 | `e_phoff` | 程序头表文件偏移 |
| 40 | 8 | `e_shoff` | 节头表文件偏移 |
| 48 | 4 | `e_flags` | 处理器相关标志 |
| 52 | 2 | `e_ehsize` | 本头大小（64） |
| 54 | 2 | `e_phentsize` | 程序头项大小（56） |
| 56 | 2 | `e_phnum` | 程序头项数 |
| 58 | 2 | `e_shentsize` | 节头项大小（64） |
| 60 | 2 | `e_shnum` | 节头项数 |
| 62 | 2 | `e_shstrndx` | 节名表所在节的索引 |

### 4.3 e_machine 常见值

| 值 | 名称 | 架构 |
| --- | --- | --- |
| 3 | `EM_386` | Intel 80386 |
| 8 | `EM_MIPS` | MIPS |
| 20 | `EM_PPC` | PowerPC |
| 21 | `EM_PPC64` | PowerPC 64 |
| 40 | `EM_ARM` | ARM 32 位 |
| 62 | `EM_X86_64` | AMD x86-64 |
| 183 | `EM_AARCH64` | ARM 64 位 |
| 243 | `EM_RISCV` | RISC-V |

### 4.4 e_flags

`e_flags` 含义由 `e_machine` 决定。例如：

- ARM：低字节编码 EABI 版本、软/硬浮点、BE8 等。
- MIPS：编码 ABI、ISA 级别、架构修订。
- x86-64、AArch64：通常为 0。

解析工具会把它按机器打印成可读文本。

### 4.5 查看 ELF 头

```console
$ aarch64-elf-readelf -h demo.o
ELF Header:
  Magic:   7f 45 4c 46 02 01 01 00 00 00 00 00 00 00 00 00
  Class:                             ELF64
  Data:                              2's complement, little endian
  Version:                           1 (current)
  OS/ABI:                            UNIX - System V
  ABI Version:                       0
  Type:                              REL (Relocatable file)
  Machine:                           AArch64
  Version:                           0x1
  Entry point address:               0x0
  Start of program headers:          0 (bytes into file)
  Start of section headers:          800 (bytes into file)
  Flags:                             0x0
  Size of this header:               64 (bytes)
  Size of program headers:           0 (bytes)
  Number of program headers:         0
  Size of section headers:           64 (bytes)
  Number of section headers:         9
  Section header string table index: 8
```

### 4.6 扩展计数

字段宽度有限，极端文件需要"逃逸"机制：

- `e_phnum == PN_XNUM`（0xffff）：真实程序头数在**第 0 个节头**的 `sh_info` 中。
- `e_shnum == 0` 且 `e_shoff != 0`：真实节头数在**第 0 个节头**的 `sh_size` 中。
- `e_shstrndx == SHN_XINDEX`（0xffff）：真实节名表索引在第 0 个节头的 `sh_link` 中。

第 0 个节头（`SHT_NULL`）平时全为 0，被借用为扩展存储。链接大程序（如 LTO 产物）时可能触发。

---

## 5. 节头表（Section Header Table）

### 5.1 节头结构（64 位）

| 偏移 | 大小 | 字段 | 说明 |
| --- | --- | --- | --- |
| 0 | 4 | `sh_name` | 节名在 `.shstrtab` 中的偏移 |
| 4 | 4 | `sh_type` | 节类型（`SHT_*`） |
| 8 | 8 | `sh_flags` | 属性标志（`SHF_*`） |
| 16 | 8 | `sh_addr` | 节在内存中的虚拟地址（可重定位文件为 0） |
| 24 | 8 | `sh_offset` | 节在文件中的偏移 |
| 32 | 8 | `sh_size` | 节大小 |
| 40 | 4 | `sh_link` | 关联的另一个节的索引（含义随类型） |
| 44 | 4 | `sh_info` | 附加信息（含义随类型） |
| 48 | 8 | `sh_addralign` | 地址对齐要求，0/1 表示无要求 |
| 56 | 8 | `sh_entsize` | 若节是固定大小项的数组，为项大小，否则 0 |

### 5.2 sh_type

| 值 | 名称 | 说明 |
| --- | --- | --- |
| 0 | `SHT_NULL` | 无效节，占位第 0 项 |
| 1 | `SHT_PROGBITS` | 程序数据，含义由程序决定（代码、常量等） |
| 2 | `SHT_SYMTAB` | 符号表 |
| 3 | `SHT_STRTAB` | 字符串表 |
| 4 | `SHT_RELA` | 带显式加数的重定位表 |
| 5 | `SHT_HASH` | 符号哈希表（SysV） |
| 6 | `SHT_DYNAMIC` | 动态链接信息 |
| 7 | `SHT_NOTE` | 附注信息 |
| 8 | `SHT_NOBITS` | 不占文件空间（`.bss`） |
| 9 | `SHT_REL` | 不带显式加数的重定位表 |
| 10 | `SHT_SHLIB` | 保留 |
| 11 | `SHT_DYNSYM` | 动态符号表 |
| 14 | `SHT_INIT_ARRAY` | 初始化函数指针数组 |
| 15 | `SHT_FINI_ARRAY` | 析构函数指针数组 |
| 16 | `SHT_PREINIT_ARRAY` | 更早的初始化数组 |
| 17 | `SHT_GROUP` | 节组 |
| 18 | `SHT_SYMTAB_SHNDX` | 符号的扩展节索引表 |
| 19 | `SHT_RELR` | 紧凑相对重定位（较新） |
| 0x6ffffff5 | `SHT_GNU_ATTRIBUTES` | GNU 属性 |
| 0x6ffffff6 | `SHT_GNU_HASH` | GNU 哈希表 |
| 0x6ffffffd | `SHT_GNU_verdef` | 版本定义 |
| 0x6ffffffe | `SHT_GNU_verneed` | 版本需求 |
| 0x6fffffff | `SHT_GNU_versym` | 版本符号表 |

### 5.3 sh_flags

| 值 | 名称 | 含义 |
| --- | --- | --- |
| 0x1 | `SHF_WRITE` | 运行时需要写 |
| 0x2 | `SHF_ALLOC` | 运行时占用内存 |
| 0x4 | `SHF_EXECINSTR` | 含可执行机器码 |
| 0x10 | `SHF_MERGE` | 内容可合并去重 |
| 0x20 | `SHF_STRINGS` | 含以 NUL 结尾的字符串，可合并 |
| 0x40 | `SHF_INFO_LINK` | `sh_info` 是节索引 |
| 0x80 | `SHF_LINK_ORDER` | 顺序受 `sh_link` 影响 |
| 0x100 | `SHF_OS_NONCONFORMING` | 需要 OS 特殊处理 |
| 0x200 | `SHF_GROUP` | 节组成员 |
| 0x400 | `SHF_TLS` | 线程局部存储 |
| 0x800 | `SHF_COMPRESSED` | 节内容被压缩（如调试节） |
| 0x00200000 | `SHF_GNU_RETAIN` | 即使未被引用也保留 |
| 0x80000000 | `SHF_EXCLUDE` | 链接时排除 |

`readelf` 把标志缩写为字母：`W`(write)、`A`(alloc)、`X`(execute)、`M`(merge)、`S`(strings)、`I`(info)、`L`(link order)、`T`(TLS)、`C`(compressed)、`E`(exclude)、`G`(group) 等。注意 `.rela.text` 的标志 `I` 就是 `SHF_INFO_LINK`。

### 5.4 sh_link 与 sh_info 的含义

两者含义随 `sh_type` 变化，常见组合：

| 节类型 | `sh_link` | `sh_info` |
| --- | --- | --- |
| `SYMTAB` / `DYNSYM` | 关联的字符串表索引 | 第一个非局部符号的索引（全局符号起点） |
| `RELA` / `REL` | 关联符号表索引 | 重定位作用的目标节索引 |
| `HASH` / `GNU_HASH` | 关联符号表索引 | 0 |
| `DYNAMIC` | 关联字符串表索引 | 0 |
| `GROUP` | 关联符号表索引 | 组内符号表条目数 |

链接器靠 `sh_info` 快速区分"哪些符号是局部的、可以重排"。这也是为什么符号表要求所有局部符号排在全局符号前面。

### 5.5 索引 0 与保留索引

节索引 0 恒为 `SHT_NULL`，且 `sh_name`、`sh_offset` 等全为 0。任何"未定义/无关联"都用 0 表示。

符号的 `st_shndx` 使用一组保留值：

| 值 | 名称 | 含义 |
| --- | --- | --- |
| 0 | `SHN_UNDEF` | 未定义（在本文件外） |
| 0xff00 | `SHN_LORESERVE` | 保留区起点 |
| 0xff00–0xff1f | `SHN_LOPROC..HIPROC` | 处理器专用 |
| 0xff20–0xff3f | `SHN_LOOS..HIOS` | 操作系统专用 |
| 0xfff1 | `SHN_ABS` | 绝对值，不随重定位改变 |
| 0xfff2 | `SHN_COMMON` | 公共符号（暂定定义） |
| 0xffff | `SHN_XINDEX` | 真实索引在 `SHT_SYMTAB_SHNDX` 表 |

---

## 6. 节（Sections）详解

### 6.1 常见节速览

| 节名 | 类型 | 标志 | 用途 |
| --- | --- | --- | --- |
| `.text` | PROGBITS | AX | 可执行机器码 |
| `.rodata` | PROGBITS | A | 只读数据（字符串常量、跳转表） |
| `.data` | PROGBITS | WA | 已初始化可写数据 |
| `.bss` | NOBITS | WA | 零初始化可写数据，不占文件空间 |
| `.tdata` | PROGBITS | WAT | 已初始化 TLS 数据 |
| `.tbss` | NOBITS | WAT | 零初始化 TLS 数据 |
| `.init` | PROGBITS | AX | 进程初始化代码 |
| `.fini` | PROGBITS | AX | 进程终止代码 |
| `.init_array` | INIT_ARRAY | WA | 初始化函数指针数组 |
| `.fini_array` | FINI_ARRAY | WA | 析构函数指针数组 |
| `.ctors` / `.dtors` | PROGBITS | WA | 旧式构造/析构数组 |
| `.got` | PROGBITS | WA | 全局偏移表 |
| `.plt` | PROGBITS | AX | 过程链接表 |
| `.got.plt` | PROGBITS | WA | 与 PLT 配合的 GOT 部分 |
| `.dynamic` | DYNAMIC | WA | 动态链接元数据 |
| `.dynsym` | DYNSYM | A | 动态符号表 |
| `.dynstr` | STRTAB | A | 动态字符串表 |
| `.hash` | HASH | A | SysV 符号哈希 |
| `.gnu.hash` | GNU_HASH | A | GNU 符号哈希 |
| `.gnu.version` | versym | A | 符号版本索引 |
| `.gnu.version_r` | verneed | A | 版本需求 |
| `.gnu.version_d` | verdef | A | 版本定义 |
| `.rela.text` | RELA | I | `.text` 的重定位 |
| `.rela.dyn` | RELA | A | 动态重定位 |
| `.rela.plt` | RELA | AI | PLT 重定位 |
| `.eh_frame` | PROGBITS | A | 栈展开信息（DWARF CFI） |
| `.eh_frame_hdr` | PROGBITS | A | 展开信息索引 |
| `.symtab` | SYMTAB | — | 完整符号表（可被 strip） |
| `.strtab` | STRTAB | — | `.symtab` 的字符串表 |
| `.shstrtab` | STRTAB | — | 节名表 |
| `.comment` | PROGBITS | MS | 编译器版本字符串 |
| `.note.*` | NOTE | A | 附注（ABI、build-id） |
| `.debug_*` | PROGBITS | — | DWARF 调试信息 |
| `.ARM.attributes` | ARM_ATTRIBUTES | — | ARM 属性 |
| `.ARM.exidx` | ARM_EXIDX | AL | ARM 异常索引 |
| `.interp` | PROGBITS | A | 动态链接器路径字符串 |
| `.gnu_debuglink` | PROGBITS | — | 指向分离的调试文件 |

### 6.2 代码与只读数据

`.text` 存放函数机器码。典型布局：`.text` 节内各函数按编译顺序排列，`-ffunction-sections` 会把每个函数放进 `.text.funcname`，便于 `--gc-sections` 单独回收。

`.rodata` 存放 `const` 全局、字符串字面量、`switch` 跳转表。现代工具链会细分 `.rodata.str1.1`、`.rodata.cst8` 等，配合 `SHF_MERGE | SHF_STRINGS` 做去重。

### 6.3 数据与 BSS

- `.data`：有非零初值，文件里真实存储初值，加载时整段映射。
- `.bss`：初值为 0，节类型 `SHT_NOBITS`，**文件里不占空间**，只记录 `sh_size`；加载器在内存中分配并清零。名字源于早期汇编的 "block started by symbol"。
- 一个常见混淆：`int x;` 在文件作用域是"暂定定义"，传统上进 `.bss`（或 COMMON）；`int x = 0;` 虽然显式写了初值，但因为全为零，GCC 通常也放进 `.bss`（可用 `-fno-zero-initialized-in-bss` 强制进 `.data`）。现代 GCC 默认 `-fno-common`，暂定定义也直接进 `.bss`。

### 6.4 符号与字符串节

- `.symtab`：`.o` 和未 strip 的可执行文件里的完整符号表，`sh_link` 指向 `.strtab`。
- `.dynsym`：运行时动态链接所需的符号子集，`sh_link` 指向 `.dynstr`。
- `.strtab` / `.dynstr`：符号名的字符串表，节本身不存长度，靠 NUL 分隔。
- `.shstrtab`：所有节名，被 ELF 头的 `e_shstrndx` 指向。

### 6.5 重定位节

命名约定 `.rela.<target>` 或 `.rel.<target>`，`<target>` 是重定位作用的目标节名（如 `.rela.text`、`.rela.data`）。动态链接的重定位通常集中到 `.rela.dyn` 和 `.rela.plt`。

### 6.6 动态链接节

- `.dynamic`：`Elf64_Dyn` 数组，每项一个 `d_tag` + `d_val`。
- `.got`：Global Offset Table，存放外部符号的运行时地址；位置无关代码通过它间接访问全局数据。
- `.plt`：Procedure Linkage Table，存放调用外部函数的桩代码。
- `.got.plt`：传统上由 PLT 使用的 GOT 子集，保存函数地址并支持延迟绑定。
- `.hash` / `.gnu.hash`：加速动态符号查找。

### 6.7 初始化与析构

`.init_array` / `.fini_array` 是函数指针数组，运行库在启动/退出时遍历调用。链接脚本常用 `KEEP` 防止被垃圾回收，并把 `__init_array_start` / `__init_array_end` 定义为边界符号。

执行顺序（glibc）：`_init` → `.init_array` → `main` → `.fini_array` → `_fini`。`DT_INIT` / `DT_INIT_ARRAY` 与 `DT_FINI` / `DT_FINI_ARRAY` 决定实际调用时机。

### 6.8 异常与栈展开

- `.eh_frame`：DWARF Call Frame Information（CFI），描述每个 PC 处如何恢复寄存器与栈，用于 C++ 异常、`backtrace`、调试器。
- `.eh_frame_hdr`：二分查找索引，加速 `dl_iterate_phdr` 与展开。
- `.ARM.exidx` / `.ARM.extab`：ARM 架构的异常索引/扩展表，作用类似 `.eh_frame`。

### 6.9 调试节

`.debug_info`、`.debug_abbrev`、`.debug_line`、`.debug_str`、`.debug_frame`、`.debug_loc`、`.debug_ranges` 等构成 DWARF 信息：类型、变量、行号映射、内联展开。它们不分配内存（无 `SHF_ALLOC`），可以 `strip --only-keep-debug` 分离成独立 `.debug` 文件，运行时用 `.gnu_debuglink` 找回。

### 6.10 元数据节

- `.comment`：编译器标识字符串，如 `GCC: (GNU) 16.2.0`。
- `.note.ABI-tag`：最低内核 ABI 要求。
- `.note.gnu.build-id`：唯一构建 ID，用于关联调试符号、崩溃转储。
- `.note.gnu.property`：CPU 特性要求（如 x86 CET、AArch64 BTI）。
- `.interp`：动态链接器路径，如 `/lib64/ld-linux-x86-64.so.2`。

### 6.11 平台专有节

- ARM：`.ARM.attributes`（属性）、`.ARM.exidx`/`.ARM.extab`。
- MIPS：`.MIPS.abiflags`、`.reginfo`。
- RISC-V：`.riscv.attributes`。
- x86：`.note.gnu.property` 携带 IBT/SHSTK。

### 6.12 节的顺序与合并

链接器按链接脚本（或默认脚本）把同名输入节合并到输出节。`SHF_MERGE` 节做内容去重；`SHF_LINK_ORDER` 保持相对顺序；`SHT_GROUP` 保证一组节要么全保留要么全丢弃（用于 COMDAT，如 C++ 模板实例、内联函数）。`--gc-sections` 从入口和保留符号出发，回收不可达的节。

---

## 7. 符号表（Symbol Table）

### 7.1 符号结构（64 位）

| 偏移 | 大小 | 字段 | 说明 |
| --- | --- | --- | --- |
| 0 | 4 | `st_name` | 名字在字符串表中的偏移，0 表示无名字 |
| 4 | 1 | `st_info` | 绑定属性 + 类型 |
| 5 | 1 | `st_other` | 可见性 |
| 6 | 2 | `st_shndx` | 所属节索引，或 `SHN_*` |
| 8 | 8 | `st_value` | 符号值（地址/偏移/对齐等） |
| 16 | 8 | `st_size` | 符号大小（函数为代码字节数，对象为字节数） |

### 7.2 st_info 编码

`st_info = (bind << 4) | (type & 0xf)`：

| bind | 名称 | 含义 |
| --- | --- | --- |
| 0 | `STB_LOCAL` | 文件内可见，不参与外部链接 |
| 1 | `STB_GLOBAL` | 全局，可被其他文件引用/定义 |
| 2 | `STB_WEAK` | 弱符号，可被强符号覆盖 |
| 10 | `STB_GNU_UNIQUE` | 全进程唯一（C++ 内联静态等） |

| type | 名称 | 含义 |
| --- | --- | --- |
| 0 | `STT_NOTYPE` | 未指定 |
| 1 | `STT_OBJECT` | 数据对象（变量、数组） |
| 2 | `STT_FUNC` | 函数 |
| 3 | `STT_SECTION` | 节（用于重定位，名字通常为空） |
| 4 | `STT_FILE` | 源文件名 |
| 5 | `STT_COMMON` | 公共块 |
| 6 | `STT_TLS` | 线程局部对象 |
| 10 | `STT_GNU_IFUNC` | 间接函数，解析时调用后返回真实地址 |

### 7.3 st_other 可见性

低 2 位是可见性：

| 值 | 名称 | 含义 |
| --- | --- | --- |
| 0 | `STV_DEFAULT` | 默认，可被覆盖/导出 |
| 1 | `STV_INTERNAL` | 处理器内部 |
| 2 | `STV_HIDDEN` | 隐藏，不导出 |
| 3 | `STV_PROTECTED` | 导出但本模块内引用不可被覆盖 |

其余高位通常保留；ARM 的 Thumb 函数由 `st_value` 的最低位（bit 0）标记，而不是靠 `st_other`。MIPS 则用 `st_other` 存放符号的 ABI/寄存器信息。

### 7.4 查看符号表

```console
$ aarch64-elf-readelf -s demo.o

Symbol table '.symtab' contains 14 entries:
   Num:    Value          Size Type    Bind   Vis      Ndx Name
     0: 0000000000000000     0 NOTYPE  LOCAL  DEFAULT  UND
     1: 0000000000000000     0 FILE    LOCAL  DEFAULT  ABS demo.c
     2: 0000000000000000     0 SECTION LOCAL  DEFAULT    1 .text
     3: 0000000000000000     0 SECTION LOCAL  DEFAULT    3 .data
     4: 0000000000000000     0 SECTION LOCAL  DEFAULT    4 .bss
     5: 0000000000000000     0 NOTYPE  LOCAL  DEFAULT    3 $d
     6: 0000000000000000     0 NOTYPE  LOCAL  DEFAULT    4 $d
     7: 0000000000000004     4 OBJECT  LOCAL  DEFAULT    3 s
     8: 0000000000000000     0 NOTYPE  LOCAL  DEFAULT    1 $x
     9: 0000000000000000     0 SECTION LOCAL  DEFAULT    5 .comment
    10: 0000000000000000     4 OBJECT  GLOBAL DEFAULT    3 g
    11: 0000000000000000     4 OBJECT  GLOBAL DEFAULT    4 bss
    12: 0000000000000000    32 FUNC    GLOBAL DEFAULT    1 add
    13: 0000000000000020    72 FUNC    GLOBAL DEFAULT    1 _start
```

要点：

- 第 0 项恒为空符号，`st_name=0`、`st_shndx=SHN_UNDEF`。
- `st_value` 在可重定位文件里是**节内偏移**，不是绝对地址。
- `$d`、`$x` 是编译器生成的映射符号（mapping symbol），标记节内代码/数据的边界。
- `STT_FILE` 符号的 `st_shndx` 为 `SHN_ABS`，值为 0。

### 7.5 局部、全局与弱符号

- 局部符号：仅本文件可见，链接器可自由重排、丢弃。
- 全局符号：参与符号解析，多个强定义会报"multiple definition"。
- 弱符号：定义可被强定义覆盖；未定义弱引用不报错，值为 0。

经典用法：

```c
__attribute__((weak)) int platform_init(void) { return 0; }
```

允许平台在别处提供强版本。C 里用 `__attribute__((weakref))` 还可以做可选引用。

### 7.6 COMMON 与暂定定义

C 里 `int x;`（文件作用域、无初值、无 `extern`）是暂定定义。传统处理方式：编译时放进 `SHN_COMMON` 符号，链接器选择最大 size/最强 align 的一份，分配在 `.bss`，从而允许"多个 `.c` 都写 `int x;` 而不冲突"。

GCC 10 起默认 `-fno-common`，暂定定义直接进 `.bss`，重复定义报错。用 `-fcommon` 恢复旧行为。这也是"旧代码升级 GCC 后 multiple definition"的常见原因。

### 7.7 符号解析规则

链接器维护全局符号表，规则：

1. 多个强定义 → 错误。
2. 一个强定义 + 若干弱定义 → 取强定义。
3. 多个弱定义 → 取任意一个（通常是第一个）。
4. 引用但无定义 → 静态链接报 undefined reference；动态链接可留待运行时。
5. 归档成员：仅当符号当前未定义时才被拉入，解决迭代依赖（见 §12.3）。

### 7.8 符号版本

共享库可用版本脚本导出多版本同名符号：

```
VERS_1.0 { global: foo; local: *; };
VERS_2.0 { global: foo; } VERS_1.0;
```

运行时 `.gnu.version`、`.gnu.version_d`、`.gnu.version_r` 记录每个动态符号绑定的版本，实现 ABI 兼容演进。

---

## 8. 字符串表（String Table）

字符串表是一段连续的、以 NUL 结尾的字节序列，节本身只给起始和长度，**第一个字节恒为 `\0`**，因此偏移 0 表示空字符串。取第 `i` 个字符串就是从偏移 `i` 读到下一个 `\0`。

```
偏移:  0  1  2  3  4  5  6  7  8 ...
内容: \0  g \0 a d d \0 b s s \0
```

- `st_name = 1` → `"g"`
- `st_name = 3` → `"add"`
- `st_name = 7` → `"bss"`

字符串可以重叠复用（后缀共享）以省空间，这是合法优化。节名表 `.shstrtab` 同理，`sh_name` 是其中的偏移。

---

## 9. 重定位（Relocation）

### 9.1 为什么需要重定位

编译单个 `.o` 时不知道外部符号的最终地址，也不知道本文件代码会被放在哪个地址。编译器先在指令/数据里填占位值，并在重定位表里记一条"这里需要在链接时按规则修正"。链接器（静态）或动态链接器（动态）据此修正。

### 9.2 REL 与 RELA

- `SHT_REL`：`Elf32_Rel`/`Elf64_Rel`，只有 `r_offset` + `r_info`，加数隐含在被修改位置的原值里。
- `SHT_RELA`：多一个显式 `r_addend`。

64 位架构普遍用 RELA（x86-64、AArch64、RISC-V 64）；32 位 ARM 用 REL，i386 也用 REL。REL 要求把加数存放在被修改的目标字段里，当目标字段太窄或本身是指令字段时就不适用；RELA 把加数单独存放，不受此限制，因此更适合定长指令与 64 位地址。

### 9.3 重定位项结构（64 位 RELA）

| 偏移 | 大小 | 字段 | 说明 |
| --- | --- | --- | --- |
| 0 | 8 | `r_offset` | 要修改的位置（ET_REL 中为节内偏移，ET_EXEC/ET_DYN 中为虚拟地址） |
| 8 | 8 | `r_info` | 符号索引 + 类型 |
| 16 | 8 | `r_addend` | 显式加数 |

`r_info` 编码：

- `Elf64_R_SYM(info) = info >> 32`
- `Elf64_R_TYPE(info) = info & 0xffffffff`
- 32 位则是高 24 位符号、低 8 位类型。

### 9.4 x86-64 常见重定位类型

| 值 | 名称 | 计算/用途 |
| --- | --- | --- |
| 1 | `R_X86_64_64` | `S + A`，64 位绝对地址 |
| 2 | `R_X86_64_PC32` | `S + A - P`，32 位 PC 相对 |
| 4 | `R_X86_64_PLT32` | `L + A - P`，调用 PLT 项 |
| 5 | `R_X86_64_COPY` | 复制符号数据到本模块 |
| 6 | `R_X86_64_GLOB_DAT` | 设置 GOT 项为 `S` |
| 7 | `R_X86_64_JUMP_SLOT` | 设置 PLT 的 GOT 项为 `S` |
| 8 | `R_X86_64_RELATIVE` | `B + A`，相对加载基址 |
| 9 | `R_X86_64_GOTPCREL` | GOT 项相对 PC |
| 10 | `R_X86_64_32` | `S + A`，32 位零扩展 |
| 11 | `R_X86_64_32S` | `S + A`，32 位符号扩展 |
| 37 | `R_X86_64_IRELATIVE` | 间接函数，`B + A` 后调用取真实地址 |
| 41 | `R_X86_64_GOTPCRELX` | 可优化为 `lea` 的 GOT 访问 |
| 42 | `R_X86_64_REX_GOTPCRELX` | 同上，带 REX 前缀 |

### 9.5 AArch64 常见重定位类型

| 值 | 名称 | 计算/用途 |
| --- | --- | --- |
| 257 | `R_AARCH64_ABS64` | `S + A`，64 位绝对地址 |
| 258 | `R_AARCH64_ABS32` | `S + A`，32 位 |
| 260 | `R_AARCH64_PREL64` | `S + A - P`，64 位 PC 相对 |
| 261 | `R_AARCH64_PREL32` | `S + A - P`，32 位 |
| 275 | `R_AARCH64_ADR_PREL_PG_HI21` | 页对齐 21 位高位，配合 `adrp` |
| 277 | `R_AARCH64_ADD_ABS_LO12_NC` | 低 12 位，配合 `add` |
| 278 | `R_AARCH64_LDST8_ABS_LO12_NC` | 低 12 位，8 位加载/存储 |
| 282 | `R_AARCH64_JUMP26` | `b` 跳转 26 位相对 |
| 283 | `R_AARCH64_CALL26` | `bl` 调用 26 位相对 |
| 311 | `R_AARCH64_ADR_GOT_PAGE` | GOT 项页地址（`adrp`） |
| 312 | `R_AARCH64_LD64_GOT_LO12_NC` | GOT 项低 12 位（`ldr`） |
| 1025 | `R_AARCH64_GLOB_DAT` | 设置 GOT 项 |
| 1026 | `R_AARCH64_JUMP_SLOT` | 设置 PLT 的 GOT 项 |
| 1027 | `R_AARCH64_RELATIVE` | `B + A` |
| 1032 | `R_AARCH64_IRELATIVE` | 间接函数 |

`adrp` + `add` 组合是 AArch64 访问全局地址的典型方式：`adrp` 的 21 位立即数编码的是相对当前 PC 的页偏移（左移 12 位后），得到目标页基址；`add` 再补上页内低 12 位。所以一个变量引用常产生成对的两条重定位。

### 9.6 一个真实重定位表

```console
$ aarch64-elf-readelf -r demo.o

Relocation section '.rela.text' at offset 0x238 contains 7 entries:
  Offset          Info           Type           Sym. Value    Sym. Name + Addend
000000000028  000a00000113 R_AARCH64_ADR_PRE 0000000000000000 g + 0
00000000002c  000a00000115 R_AARCH64_ADD_ABS 0000000000000000 g + 0
000000000034  000300000113 R_AARCH64_ADR_PRE 0000000000000000 .data + 4
000000000038  000300000115 R_AARCH64_ADD_ABS 0000000000000000 .data + 4
000000000048  000c0000011b R_AARCH64_CALL26  0000000000000000 add + 0
000000000050  000b00000113 R_AARCH64_ADR_PRE 0000000000000000 bss + 0
000000000054  000b00000115 R_AARCH64_ADD_ABS 0000000000000000 bss + 0
```

解读第一行：`Info = 0x000a00000113`，符号索引 `0x000a = 10`（即 `g`），类型 `0x113 = 275`（`ADR_PREL_PG_HI21`）。`readelf` 自动把符号名和加数也打印出来。

### 9.7 静态链接重定位 vs 动态重定位

- **静态（链接时）重定位**：链接器在生成可执行文件时就把值填好。可执行文件（`ET_EXEC`）里的 `.rela.text` 等通常被应用后删除（或仅保留部分）。
- **动态（加载时）重定位**：地址要等加载才知道，链接器把信息放进 `.rela.dyn` / `.rela.plt`，运行时由动态链接器处理。
- **相对重定位**（`RELATIVE`）：`B + A`，只依赖加载基址 `B`，无需查符号，是 PIE 的主力，处理很快。
- **RELR**：把大量 `RELATIVE` 压缩成位图，减少体积。

### 9.8 GOT 与 PLT 原理

位置无关代码不能直接写绝对地址，于是引入两层间接：

```
调用者 --bl--> .plt 桩 --间接跳转--> [GOT 项] --指向--> 真实函数
```

延迟绑定（lazy binding）流程：

1. 首次调用：GOT 项指向 PLT 解析桩，解析桩把该槽对应的重定位项索引（即 PLT 槽索引）压栈，跳到动态链接器。
2. 动态链接器解析符号，把真实地址写回 GOT 项。
3. 后续调用：直接经 GOT 跳到真实函数，不再进入解析桩。

`LD_BIND_NOW=1` 或链接 `-z now` 会让所有符号在加载时立即解析（配合 `RELRO` 提升安全性）。

数据访问的 GOT 用法：PIC 代码通过 `GOT` 里保存的变量地址间接读写，避免绝对寻址。

---

## 10. 程序头（Program Header）与段

### 10.1 段与节的区别

| 维度 | 节（section） | 段（segment） |
| --- | --- | --- |
| 面向 | 链接器、调试器 | 加载器、内核 |
| 粒度 | 细，语义化 | 粗，按权限/地址打包 |
| 描述 | 节头表 | 程序头表 |
| 内存属性 | `sh_flags` | `p_flags` |
| 存在性 | 可执行文件可无（strip 后） | 可执行/共享对象必需 |

一个段可包含多个节，只要它们的权限与地址布局相容。例如典型 `R E` 段包含 `.init`、`.plt`、`.text`、`.fini`；`RW` 段包含 `.init_array`、`.got`、`.data`、`.bss`。

### 10.2 程序头结构（64 位）

| 偏移 | 大小 | 字段 | 说明 |
| --- | --- | --- | --- |
| 0 | 4 | `p_type` | 段类型（`PT_*`） |
| 4 | 4 | `p_flags` | 权限（`PF_*`） |
| 8 | 8 | `p_offset` | 段在文件中的偏移 |
| 16 | 8 | `p_vaddr` | 段在内存中的虚拟地址 |
| 24 | 8 | `p_paddr` | 物理地址（一般系统上无意义） |
| 32 | 8 | `p_filesz` | 文件中大小 |
| 40 | 8 | `p_memsz` | 内存中大小（≥ `p_filesz`） |
| 48 | 8 | `p_align` | 对齐要求 |

注意：32 位程序头字段顺序不同，`p_flags` 在最后。

### 10.3 p_type

| 值 | 名称 | 说明 |
| --- | --- | --- |
| 0 | `PT_NULL` | 未使用 |
| 1 | `PT_LOAD` | 可加载段（核心） |
| 2 | `PT_DYNAMIC` | 动态链接信息 |
| 3 | `PT_INTERP` | 动态链接器路径 |
| 4 | `PT_NOTE` | 附注 |
| 5 | `PT_SHLIB` | 保留 |
| 6 | `PT_PHDR` | 程序头表自身在内存中的位置 |
| 7 | `PT_TLS` | 线程局部存储模板 |
| 0x6474e550 | `PT_GNU_EH_FRAME` | `.eh_frame_hdr` |
| 0x6474e551 | `PT_GNU_STACK` | 栈权限声明 |
| 0x6474e552 | `PT_GNU_RELRO` | 加载后只读区域 |
| 0x6474e553 | `PT_GNU_PROPERTY` | GNU 属性（CET/BTI） |
| 0x70000000+ | `PT_LOPROC..` | 处理器专用 |
| 0x60000000–0x6fffffff | `PT_LOOS..PT_HIOS` | 操作系统专用（GNU 扩展值落在其中） |

### 10.4 p_flags

| 值 | 名称 | 含义 |
| --- | --- | --- |
| 0x1 | `PF_X` | 可执行 |
| 0x2 | `PF_W` | 可写 |
| 0x4 | `PF_R` | 可读 |

`readelf` 用 `R`、`W`、`E` 三个字母表示（E 是它对 execute 的显示惯例）。

### 10.5 查看程序头

```console
$ aarch64-elf-readelf -l demo.elf

Elf file type is EXEC (Executable file)
Entry point 0x400020
There are 2 program headers, starting at offset 64

Program Headers:
  Type           Offset             VirtAddr           PhysAddr
                 FileSiz            MemSiz              Flags  Align
  LOAD           0x0000000000010000 0x0000000000400000 0x0000000000400000
                 0x0000000000000068 0x0000000000000068  R E    0x10000
  LOAD           0x0000000000010068 0x0000000000410068 0x0000000000410068
                 0x0000000000000008 0x0000000000000010  RW     0x10000

 Section to Segment mapping:
  Segment Sections...
   00     .text
   01     .data .bss
```

第二个 `LOAD` 段 `FileSiz=8`、`MemSiz=0x10`：多出的 8 字节就是 `.bss`，文件里没有，加载时补零。

### 10.6 节到段的映射

`readelf -l` 末尾的 "Section to Segment mapping" 展示每个段包含哪些节。链接器用 `PHDRS` 或默认规则把节按"地址连续 + 权限相容"归组。一个节若不属于任何 `PT_LOAD`，就不会被加载（如调试节、符号表）。

### 10.7 加载过程

内核对 `ET_EXEC` 的加载大致如下：

```
校验 e_ident 魔数、类别、字节序
遍历程序头，对每个 PT_LOAD：
    计算页对齐的文件偏移与虚拟地址
    mmap 文件内容（p_filesz 字节），权限按 p_flags
    若 p_memsz > p_filesz，把 [filesz, memsz) 清零（匿名零页）
若存在 PT_INTERP：
    读取解释器路径，把控制权交给动态链接器
否则：
    从 e_entry 开始执行
```

对 `ET_DYN`（PIE/共享库），还需先选定一个加载基址 `B`，把所有 `p_vaddr` 加上 `B`，再应用重定位。`p_align` 通常要求 `p_vaddr ≡ p_offset (mod page_size)`，否则无法直接 `mmap`。

---

## 11. 动态链接

### 11.1 动态链接器

动态链接器（如 `ld-linux-x86-64.so.2`、`ld-linux-aarch64.so.1`）本身也是一个共享对象，但被内核以特殊方式启动。它负责：

1. 加载主程序依赖的共享库（`DT_NEEDED`）。
2. 建立全局符号表与查找作用域。
3. 应用重定位（`.rela.dyn`、`.rela.plt`）。
4. 调用各模块的初始化函数（`.init_array`）。
5. 把控制权交给主程序 `e_entry`。

### 11.2 PT_INTERP 与 .interp

`PT_INTERP` 指向 `.interp` 节，内容是解释器路径字符串（以 NUL 结尾）。内核读它并启动对应解释器。`patchelf --set-interpreter` 可修改。

### 11.3 .dynamic 与 DT_*

`.dynamic` 是 `Elf64_Dyn` 数组，每项 `{ d_tag, d_un }`（`d_val` 或 `d_ptr`，共用 8 字节），以 `DT_NULL` 结束。常见项：

| Tag | 名称 | 说明 |
| --- | --- | --- |
| 0 | `DT_NULL` | 数组结束 |
| 1 | `DT_NEEDED` | 依赖库名字符串偏移（`.dynstr`） |
| 2/3 | `DT_PLTRELSZ`/`DT_PLTGOT` | PLT 重定位大小/GOT 地址 |
| 4 | `DT_HASH` | SysV 哈希表地址 |
| 5 | `DT_STRTAB` | `.dynstr` 地址 |
| 6 | `DT_SYMTAB` | `.dynsym` 地址 |
| 7/8/9 | `DT_RELA`/`SZ`/`ENT` | `.rela.dyn` 地址/大小/项大小 |
| 10 | `DT_STRSZ` | `.dynstr` 大小 |
| 11 | `DT_SYMENT` | `.dynsym` 项大小 |
| 12/13 | `DT_INIT`/`DT_FINI` | 初始化/析构函数地址 |
| 14 | `DT_SONAME` | 本库的 soname |
| 15/29 | `DT_RPATH`/`DT_RUNPATH` | 搜索路径 |
| 17/18/19 | `DT_REL`/`SZ`/`ENT` | `.rel.dyn`（REL 架构） |
| 20 | `DT_PLTREL` | PLT 重定位用 REL 还是 RELA |
| 21 | `DT_DEBUG` | 供调试器写入 |
| 22 | `DT_TEXTREL` | 存在对只读段的重定位（不安全） |
| 23 | `DT_JMPREL` | PLT 重定位表地址 |
| 24 | `DT_BIND_NOW` | 立即绑定所有符号 |
| 25/26/27/28 | `DT_INIT_ARRAY` 等 | 初始化/析构数组 |
| 0x6ffffef5 | `DT_GNU_HASH` | GNU 哈希表地址 |
| 0x6ffffff0 | `DT_VERSYM` | 版本符号表 |
| 0x6ffffffb | `DT_FLAGS_1` | 扩展标志（`DF_1_*`） |
| 0x6ffffffc/0x6ffffffe | `DT_VERDEF`/`DT_VERNEED` | 版本定义/需求 |

### 11.4 符号查找与哈希

动态链接器按名字查动态符号。传统 `.hash`（SysV）提供桶数组 + 链；`.gnu.hash` 用布隆过滤器 + 桶 + 链，查找更快、体积更小，现代链接器默认生成。

查找作用域：主程序优先（`-Bsymbolic`/`DF_SYMBOLIC` 只影响库内部引用是否参与全局插入，不改变这一顺序），然后是 `LD_PRELOAD` 预加载的库，再按 `DT_NEEDED` 广度优先遍历依赖。同名符号先被找到者胜出——这就是符号插入（interposition）与 `LD_PRELOAD` 劫持函数的原理。

### 11.5 延迟绑定

见 §9.8。`LD_BIND_NOW`、`-z now`、`DT_BIND_NOW` 均可强制立即绑定。

### 11.6 RELRO

Relocation Read-Only：把 `.got` 等加载后不再变化的重定位区域在解析完成后 `mprotect` 成只读，防止 GOT 劫持。

- **Partial RELRO**（默认）：`.got.plt` 之外的部分只读，PLT 仍可延迟绑定。
- **Full RELRO**（`-z relro -z now`）：全部 GOT 只读，代价是启动时解析所有符号。

动态链接器依据 `PT_GNU_RELRO` 段确定只读范围，在重定位处理完成后对其调用 `mprotect`。

### 11.7 RPATH、RUNPATH 与搜索

- `DT_RPATH`（旧）：优先于 `LD_LIBRARY_PATH`。
- `DT_RUNPATH`（新）：在 `LD_LIBRARY_PATH` 之后。
- 用 `$ORIGIN` 表示可执行文件所在目录，便于打包相对路径。
- 搜索顺序大致：`RPATH` → `LD_LIBRARY_PATH` → `RUNPATH` → 缓存 `/etc/ld.so.cache` → 默认目录。

### 11.8 其他

- `LD_PRELOAD`：预加载库，可覆盖后续符号。
- `LD_DEBUG=libs,bindings`：观察动态链接器行为。
- `dlopen` / `dlsym`：运行时加载与取符号。
- `DT_FILTER` / `DT_AUXILIARY`：符号过滤/辅助库（Solaris 传统）。
- `ldconfig`：维护 soname → 文件路径缓存。

---

## 12. 可重定位文件与静态链接

### 12.1 ET_REL 的构成

`.o` 里所有节的 `sh_addr = 0`，`st_value` 是节内偏移。重定位表记录"哪里需要修正、引用哪个符号、用哪种算法"。还可能包含：

- `SHT_GROUP` + `COMDAT` 符号：把模板实例、内联函数等"多个目标文件可能重复定义"的节分组，链接器只保留一份。
- `.ARM.attributes`、`.note.GNU-stack` 等元数据。

### 12.2 链接器如何合并

链接器（`ld`）主要步骤：

1. **符号解析**：收集所有输入文件的符号，按 §7.7 规则消解。
2. **节合并**：按链接脚本把同名节合并，分配虚拟地址。
3. **重定位**：遍历重定位表，计算 `S`、`A`、`P`，写回目标位置。
4. **生成输出**：写节头、程序头、段。

其中 `S` 是符号地址，`A` 是加数，`P` 是被修改位置地址（`PC32` 等相对类型用）。对绝对类型，公式为 `S + A`；对 PC 相对类型，为 `S + A - P`。

### 12.3 归档与 ar

静态库 `.a` 是 `ar` 归档，成员是 `.o`。链接器**按需**拉取：从左到右扫描，只有当某成员定义了当前未解析的符号时才加入。这带来顺序依赖：

```console
$ cc main.o -lfoo -lbar
```

若 `foo` 需要 `bar` 的符号，`-lbar` 必须放在 `-lfoo` 之后。用 `--start-group ... --end-group` 可迭代解析打破顺序限制（代价是变慢）。

查看归档：`ar t libfoo.a`、`nm -A libfoo.a`。

### 12.4 减小体积

- `-ffunction-sections -fdata-sections`：每个函数/数据独立成节。
- `--gc-sections`：回收不可达节；配合 `KEEP` 保护入口、初始化数组。
- `-flto`：跨模块内联与死代码消除（LTO）。
- `strip`：删除符号与调试节。
- `-Os` / `-Oz`：优化体积。

### 12.5 LTO

LTO（Link Time Optimization）把中间表示（GIMPLE/LLVM IR）放进特殊节（`.gnu.lto_*` 或 `SHT_LLVM_*`），链接时重新优化。产物节数可能非常多，触发 §4.6 的扩展计数。可用 `-ffat-lto-objects` 同时保留普通代码以兼容非 LTO 工具。

---

## 13. 可执行文件与位置无关代码

### 13.1 ET_EXEC

`ET_EXEC` 使用固定虚拟地址（如 `0x400000`）。加载简单、运行快，但无法随机化地址，且不能作为共享库被 `dlopen`。现代发行版已基本改用 PIE。

### 13.2 ET_DYN、PIE 与 ASLR

- `ET_DYN` 既表示共享库，也表示 **PIE**（Position-Independent Executable）。
- 二者区别：PIE 有 `DT_FLAGS_1` 中的 `DF_1_PIE`；动态链接的 PIE 还带 `PT_INTERP`，而静态链接的 PIE（`-static-pie`）没有 `PT_INTERP`。共享库通常没有 `DF_1_PIE`。
- 内核为 `ET_DYN` 选择加载基址 `B`（随机化即 ASLR），所有 `p_vaddr` 加上 `B`。
- 代码必须位置无关：用 PC 相对寻址、GOT、PLT，避免绝对地址。编译选项 `-fPIE -pie`。

`-no-pie` 生成 `ET_EXEC`；`-shared` 生成库；`-static-pie` 生成无解释器的自包含 PIE。

### 13.3 加载基址与重定位

`B` 一旦确定：

- `RELATIVE` 项：`*(addr) = B + A`。
- `GLOB_DAT` / `JUMP_SLOT`：`*(addr) = S`（`S` 已是含 `B` 的运行时地址）。
- 调试时用 `readelf -h` 看 `e_type`，用 `/proc/<pid>/maps` 看实际映射与基址。

---

## 14. 线程局部存储（TLS）

### 14.1 模型

TLS 让每个线程拥有变量的独立副本。ELF 用 `PT_TLS` 段描述模板：`.tdata`（已初始化）+ `.tbss`（零初始化）。运行时系统为每个线程按模板分配一块区域。

访问模型（x86-64 为例，由编译选项决定）：

- **Local Exec**：可执行文件内访问自身 TLS，直接 `%fs:offset`，最快。
- **Initial Exec**：GOT 项里保存的是该 TLS 变量相对线程指针的偏移，访问时把 GOT 项取出再加上线程指针（x86-64 的 `%fs:0`）。
- **General Dynamic**：最通用，通过 `__tls_get_addr` 运行时解析，支持 `dlopen`。
- **Local Dynamic**：模块内多个 TLS 变量共享一次解析。

AArch64 用 `TPIDR_EL0` 寄存器作线程指针，重定位如 `R_AARCH64_TLSLE_*`、`R_AARCH64_TLSIE_*`、`R_AARCH64_TLSGD_*`。

### 14.2 相关节与段

| 名称 | 说明 |
| --- | --- |
| `.tdata` | 已初始化 TLS 数据 |
| `.tbss` | 零初始化 TLS（`SHT_NOBITS`） |
| `PT_TLS` | TLS 模板段 |
| `STT_TLS` | TLS 符号类型 |
| `R_*_TLS*` | TLS 重定位 |

`st_value` 对 TLS 符号是相对于 TLS 块起点的偏移，而非普通地址。

---

## 15. 特殊机制与扩展

### 15.1 附注与 build-id

`SHT_NOTE` 节由若干 note 组成，每个 note 含 `namesz`、`descsz`、`type`、`name`（4 字节对齐）、`desc`（4 字节对齐）。常见：

- `.note.gnu.build-id`：默认 20 字节（即 40 个十六进制字符）的构建 ID，`file` 与调试工具用它匹配符号文件。
- `.note.ABI-tag`：声明所需内核 ABI 与最低版本。
- `.note.gnu.property`：CPU 特性要求。

### 15.2 .eh_frame 与栈展开

`.eh_frame` 用 DWARF CFI 描述"任意 PC 处如何恢复被调用者保存寄存器与返回地址"。异常处理、`backtrace()`、`perf`、调试器都依赖它。`.eh_frame_hdr` 是它的二分查找索引。可用 `readelf --debug-dump=frames` 查看。

### 15.3 init/fini 数组的执行

链接器定义 `__init_array_start` / `__init_array_end` 等边界符号，运行库据此遍历。优先级可用 `__attribute__((constructor(101)))` 控制（数字越小越早，保留 0–100）。析构逆序执行。

### 15.4 DWARF 概览

DWARF 是独立于 ELF 的调试信息标准，ELF 只是载体（`.debug_*` 节）。核心概念：

- **DIE**（Debugging Information Entry）：树状描述类型、变量、函数。
- **Abbrev**：DIE 的字段模板。
- **Line table**：地址 ↔ 源文件行号映射。
- **CFI**：栈展开规则。

用 `readelf --debug-dump=info,decodedline`、`llvm-dwarfdump`、`objdump -g` 查看。

### 15.5 IFUNC

`STT_GNU_IFUNC` 符号的解析会**调用**一个解析函数，由它返回真实实现地址，常用于运行时选择 `memcpy` 的最优版本（如 AVX512）。跨模块引用全局 IFUNC 时通常用 `GLOB_DAT`/`JUMP_SLOT`，由动态链接器识别并调用解析函数；若解析函数地址本身是加载基址相关的（本地 IFUNC），则用 `IRELATIVE`。

### 15.6 GNU property 与硬件加固

`PT_GNU_PROPERTY` / `.note.gnu.property` 携带：

- x86：`GNU_PROPERTY_X86_FEATURE_1_IBT`（间接分支跟踪）、`SHSTK`（影子栈）。
- AArch64：`GNU_PROPERTY_AARCH64_FEATURE_1_BTI`（分支目标识别）、`PAC`（指针认证）。

加载器据此决定是否启用相应保护，防止 ROP/JOP。

---

## 16. 工具链实操

### 16.1 readelf

`readelf` 是只读分析 ELF 的首选工具，不依赖 BFD：

| 选项 | 作用 |
| --- | --- |
| `-h` | ELF 头 |
| `-l` | 程序头（段） |
| `-S` | 节头表 |
| `-s` | 符号表 |
| `-r` | 重定位 |
| `-d` | 动态节 |
| `-n` | note |
| `-V` | 符号版本 |
| `-A` | 架构属性 |
| `-e` | 全部头（= `-h -l -S`） |
| `-x <sec>` | 以十六进制转储某节 |
| `-p <sec>` | 以字符串转储某节 |
| `-W` | 宽输出，不折行 |
| `--debug-dump=...` | 转储调试信息 |
| `--dyn-syms` | 只列动态符号 |
| `--string-dump=.comment` | 转储字符串节 |

### 16.2 objdump

`objdump` 偏重反汇编：

```console
$ objdump -d prog.elf            # 反汇编可执行节
$ objdump -d -j .text prog.elf   # 只反汇编 .text
$ objdump -dr prog.o             # 反汇编并显示重定位
$ objdump -s -j .rodata prog.elf # 十六进制转储
$ objdump -h prog.elf            # 节摘要
$ objdump -t prog.elf            # 符号表
$ objdump -R prog.elf            # 动态重定位
$ objdump -p prog.elf            # 私有头（含动态节）
```

### 16.3 nm

```console
$ nm -C prog.elf          # 解码 C++ 名字
$ nm -D libfoo.so         # 动态符号
$ nm -u prog.o            # 未定义符号
$ nm -A libfoo.a          # 显示成员名
$ nm --defined-only prog  # 只看定义
```

`nm` 的字母代码：`T/t` 代码段、`D/d` 数据段、`B/b` BSS、`R/r` 只读、`U` 未定义、`W/w` 弱、`V/v` 弱对象、`A` 绝对值。

### 16.4 objcopy

`objcopy` 转换格式、增删节、定义符号：

```console
$ objcopy -O binary kernel.elf kernel.bin      # ELF → 纯二进制
$ objcopy -O ihex -j .text prog.elf prog.hex   # 只保留 .text 转 ihex
$ objcopy --only-keep-debug prog prog.debug    # 抽出调试信息
$ objcopy --strip-debug prog prog.stripped
$ objcopy --add-gnu-debuglink=prog.debug prog.stripped
$ objcopy --set-section-flags .mydata=alloc,load,readonly prog
$ objcopy --redefine-sym old=new prog
```

`-O binary` 只输出 `SHF_ALLOC` 且非 `NOBITS` 节的内容，并按 `LMA` 铺开，这正是裸机镜像生成的核心。

### 16.5 strip

```console
$ strip prog.elf                 # 删除所有符号与调试节
$ strip --strip-debug prog.elf   # 只删调试节，保留符号
$ strip --strip-unneeded lib.so  # 删除动态链接不需要的符号
```

strip 后 `.symtab`/`.strtab`/`.debug_*` 消失，但 `.dynsym`/`.dynstr` 保留，否则动态链接失败。

### 16.6 size

```console
$ size prog.elf
   text    data     bss     dec     hex filename
   1200     256      64    1520     5f0 prog.elf
$ size -A prog.elf   # 按节明细
```

`text` 含代码与只读，`data` 含已初始化可写，`bss` 含零初始化。

### 16.7 其他工具

- `ldd prog`：显示动态依赖（本质是设置 `LD_TRACE_LOADED_OBJECTS` 运行程序）。
- `patchelf`：修改解释器、rpath、soname、增删 `DT_NEEDED`。
- `chrpath`：修改 rpath。
- `strings prog`：提取可打印字符串。
- `eu-elflint` / `llvm-readelf --elf-linker`：校验一致性。
- `gdb`：`info files`、`info sharedlibrary`、`maintenance info sections`。

### 16.8 手工解析

用十六进制查看器（`xxd`）直接读：

```console
$ xxd -l 64 demo.o
00000000: 7f45 4c46 0201 0100 0000 0000 0000 0000  .ELF............
00000010: 0100 b700 0100 0000 0000 0000 0000 0000  ................
00000020: 0000 0000 0000 0000 2003 0000 0000 0000  ........ .......
00000030: 0000 0000 4000 0000 0000 4000 0900 0800  ....@.....@.....
```

逐字段解读（小端）：

- `7f 45 4c 46`：魔数 `\x7fELF`。
- `02`：`EI_CLASS = ELFCLASS64`；`01`：`EI_DATA = ELFDATA2LSB`；`01`：版本 1。
- 偏移 `0x10`：`01 00` → `e_type = 1`（`ET_REL`）。
- 偏移 `0x12`：`b7 00` → `e_machine = 0x00b7 = 183`（`EM_AARCH64`）。
- 偏移 `0x14`：`01 00 00 00` → `e_version = 1`。
- 偏移 `0x18`：8 字节全 0 → `e_entry = 0`（`.o` 无入口）。
- 偏移 `0x20`：8 字节全 0 → `e_phoff = 0`（无程序头）。
- 偏移 `0x28`：`20 03 00 00 00 00 00 00` → `e_shoff = 0x320 = 800`。
- 偏移 `0x30`：`00 00 00 00` → `e_flags = 0`。
- 偏移 `0x34`：`40 00` → `e_ehsize = 0x40 = 64`；`0x36`：`00 00` → `e_phentsize = 0`。
- 偏移 `0x38`：`00 00` → `e_phnum = 0`；`0x3a`：`40 00` → `e_shentsize = 64`。
- 偏移 `0x3c`：`09 00` → `e_shnum = 9`；`0x3e`：`08 00` → `e_shstrndx = 8`。

逐字段核对能验证对布局的理解，也能暴露字节序/位宽判断错误。

### 16.9 从零解析 ELF（C 示例）

下面代码用结构体映射 ELF 头与节头，打印节名。假定本机字节序与文件一致、且为 64 位。

```c
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define EI_NIDENT 16

typedef struct {
    uint8_t  e_ident[EI_NIDENT];   /* 魔数、类别、字节序、OSABI */
    uint16_t e_type;               /* ET_REL / ET_EXEC / ET_DYN */
    uint16_t e_machine;            /* EM_* */
    uint32_t e_version;            /* 恒为 1 */
    uint64_t e_entry;              /* 入口虚拟地址 */
    uint64_t e_phoff;              /* 程序头表偏移 */
    uint64_t e_shoff;              /* 节头表偏移 */
    uint32_t e_flags;              /* 处理器相关标志 */
    uint16_t e_ehsize;             /* ELF 头大小 */
    uint16_t e_phentsize;          /* 程序头项大小 */
    uint16_t e_phnum;              /* 程序头项数 */
    uint16_t e_shentsize;          /* 节头项大小 */
    uint16_t e_shnum;              /* 节头项数 */
    uint16_t e_shstrndx;           /* 节名表节索引 */
} Elf64_Ehdr;

typedef struct {
    uint32_t sh_name;              /* 节名在 .shstrtab 中的偏移 */
    uint32_t sh_type;              /* SHT_* */
    uint64_t sh_flags;             /* SHF_* */
    uint64_t sh_addr;              /* 运行时虚拟地址 */
    uint64_t sh_offset;            /* 文件偏移 */
    uint64_t sh_size;              /* 节大小 */
    uint32_t sh_link;              /* 关联节索引 */
    uint32_t sh_info;              /* 附加信息 */
    uint64_t sh_addralign;         /* 对齐 */
    uint64_t sh_entsize;           /* 数组项大小 */
} Elf64_Shdr;

/* 结构体布局必须与文件格式逐字节一致 */
_Static_assert(sizeof(Elf64_Ehdr) == 64, "bad Elf64_Ehdr");
_Static_assert(sizeof(Elf64_Shdr) == 64, "bad Elf64_Shdr");

static uint8_t *read_file(const char *path, size_t *out_len) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *buf = malloc((size_t)n);
    if (buf && fread(buf, 1, (size_t)n, f) != (size_t)n) {
        free(buf);
        buf = NULL;
    }
    fclose(f);
    *out_len = (size_t)n;
    return buf;
}

int main(int argc, char **argv) {
    if (argc != 2) {
        fprintf(stderr, "usage: %s <elf>\n", argv[0]);
        return 1;
    }
    size_t len = 0;
    uint8_t *buf = read_file(argv[1], &len);
    if (!buf || len < sizeof(Elf64_Ehdr)) {
        fprintf(stderr, "read failed\n");
        return 1;
    }
    /* 魔数校验：非 ELF 直接拒绝 */
    if (memcmp(buf, "\x7f" "ELF", 4) != 0) {
        fprintf(stderr, "not an ELF\n");
        return 1;
    }
    const Elf64_Ehdr *eh = (const Elf64_Ehdr *)buf;
    /* 类别必须为 64 位，否则后续结构体解读错误 */
    if (eh->e_ident[4] != 2) {
        fprintf(stderr, "only ELF64 supported\n");
        return 1;
    }
    printf("type=%u machine=%u entry=0x%llx sections=%u\n",
           eh->e_type, eh->e_machine,
           (unsigned long long)eh->e_entry, eh->e_shnum);

    /* 节头表基址 = e_shoff，项大小由 e_shentsize 给出 */
    const Elf64_Shdr *sh = (const Elf64_Shdr *)(buf + eh->e_shoff);
    /* 节名字符串表：先定位到 .shstrtab 节，取其数据区 */
    const Elf64_Shdr *shstr = &sh[eh->e_shstrndx];
    const char *strtab = (const char *)(buf + shstr->sh_offset);

    for (uint16_t i = 0; i < eh->e_shnum; i++) {
        printf("  [%2u] %-20s type=%u addr=0x%llx size=%llu\n",
               i, strtab + sh[i].sh_name, sh[i].sh_type,
               (unsigned long long)sh[i].sh_addr,
               (unsigned long long)sh[i].sh_size);
    }
    free(buf);
    return 0;
}
```

运行效果：

```console
$ cc -o elfparse elfparse.c && ./elfparse demo.o
type=1 machine=183 entry=0x0 sections=9
  [ 0]                      type=0 addr=0x0 size=0
  [ 1] .text                type=1 addr=0x0 size=104
  [ 2] .rela.text           type=4 addr=0x0 size=168
  [ 3] .data                type=1 addr=0x0 size=8
  [ 4] .bss                 type=8 addr=0x0 size=4
  [ 5] .comment             type=1 addr=0x0 size=19
  [ 6] .symtab              type=2 addr=0x0 size=336
  [ 7] .strtab              type=3 addr=0x0 size=31
  [ 8] .shstrtab            type=3 addr=0x0 size=58
```

---

## 17. 安全与加固

### 17.1 NX 与 GNU_STACK

`PT_GNU_STACK` 声明栈是否需要可执行。`p_flags` 为 `RW` 表示不可执行（NX，No-eXecute），为 `RWX` 表示可执行。现代链接器默认生成不可执行栈；汇编文件需有 `.section .note.GNU-stack,"",@progbits` 才不会强制 `RWX`。

### 17.2 PIE 与 ASLR

PIE（`ET_DYN`）+ 内核 ASLR 随机化代码、库、栈、堆的基址，抬高利用门槛。用 `-fPIE -pie` 生成，`-no-pie` 关闭。

### 17.3 RELRO

见 §11.6。Full RELRO 让 GOT 只读，抵御 GOT 覆写。

### 17.4 栈保护

`-fstack-protector-strong` 在函数栈帧插入 canary，返回前校验，检测溢出。canary 值来自 TLS（`%fs:0x28` / `TPIDR_EL0` 偏移）。

### 17.5 BTI/PAC/CET

- AArch64：`-mbranch-protection=standard` 生成 BTI（分支目标）与 PAC（返回地址签名），并在 `.note.gnu.property` 声明。
- x86：`-fcf-protection=full` 生成 IBT 与影子栈指令。

### 17.6 其他

- `-D_FORTIFY_SOURCE=2`：编译期/运行期检查缓冲区操作。
- `-Wl,-z,noexecstack`、`-Wl,-z,now`、`-Wl,-z,relro`。
- `DT_TEXTREL` 表示存在对只读段的重定位，通常应避免。
- `-fvisibility=hidden` 减少导出符号，缩小攻击面并加速加载。
- 校验构建 ID、签名（`signelf`、IMA、dm-verity 等）。

---

## 18. 常见陷阱

1. **直接强转结构体指针读取**：遇到不同字节序、32/64 位、结构体填充时会错位。应先校验 `e_ident`，并用定宽类型。
2. **忽略 `p_memsz > p_filesz`**：`.bss` 部分必须清零，否则残留数据泄漏。
3. **假设节按地址有序**：文件里节可以乱序；`sh_offset` 才是权威。
4. **`SHT_NOBITS` 却去读文件偏移**：`.bss` 的 `sh_offset` 指向位置无意义，不要按 `sh_size` 读文件。
5. **strip 掉 `.dynsym`**：动态链接失败；`strip` 会保留它，但手工 `objcopy --remove-section` 要小心。
6. **忘了 `.init_array` 的 `KEEP`**：`--gc-sections` 会回收，构造函数不执行。
7. **`-fno-common` 迁移后 multiple definition**：见 §7.6。
8. **静态库链接顺序**：见 §12.3。
9. **PC 相对重定位溢出**：`R_*_PC32` 目标超出 ±2GB 时报 "relocation truncated to fit"；需 `-mcmodel=large` 或改写代码。
10. **`.o` 的 `st_value` 当绝对地址用**：可重定位文件里它是节内偏移。
11. **`e_phnum`/`e_shnum` 溢出**：大文件要用扩展计数（§4.6）。
12. **手工改 ELF 不更新校验**：某些加载器/签名会校验；改节大小可能破坏布局。
13. **TLS `st_value` 当普通地址**：它是 TLS 块内偏移。
14. **误把 `.rela.plt` 与 `.rela.dyn` 混为一谈**：前者供 PLT 延迟绑定，后者是普通动态重定位。
15. **`readelf` 显示 `Ndx` 为 `UND`/`ABS`/`COM`**：分别表示未定义、绝对值、公共符号，不是节索引。

---

## 19. 附录：速查表

### 19.1 ELF 头字段（64 位）

`e_ident[16]` `e_type` `e_machine` `e_version` `e_entry` `e_phoff` `e_shoff` `e_flags` `e_ehsize` `e_phentsize` `e_phnum` `e_shentsize` `e_shnum` `e_shstrndx`

### 19.2 e_ident 索引

`0-3` 魔数、`4` class、`5` data、`6` version、`7` osabi、`8` abiversion、`9-15` pad

### 19.3 常用节类型

`SHT_NULL` `SHT_PROGBITS` `SHT_SYMTAB` `SHT_STRTAB` `SHT_RELA` `SHT_HASH` `SHT_DYNAMIC` `SHT_NOTE` `SHT_NOBITS` `SHT_REL` `SHT_DYNSYM` `SHT_INIT_ARRAY` `SHT_FINI_ARRAY` `SHT_GROUP` `SHT_GNU_HASH`

### 19.4 常用段类型

`PT_LOAD` `PT_DYNAMIC` `PT_INTERP` `PT_NOTE` `PT_PHDR` `PT_TLS` `PT_GNU_EH_FRAME` `PT_GNU_STACK` `PT_GNU_RELRO` `PT_GNU_PROPERTY`

### 19.5 符号绑定与类型

绑定：`LOCAL` `GLOBAL` `WEAK` `GNU_UNIQUE`；类型：`NOTYPE` `OBJECT` `FUNC` `SECTION` `FILE` `COMMON` `TLS` `GNU_IFUNC`

### 19.6 工具选项速查

`readelf -h -l -S -s -r -d -n -V -A -W`、`objdump -d -h -t -R -s`、`nm -C -D -u -A`、`objcopy -O -j --only-keep-debug --add-gnu-debuglink`、`strip --strip-debug --strip-unneeded`、`size -A`、`ldd`、`patchelf`

### 19.7 关键公式

- 绝对重定位：`S + A`
- PC 相对重定位：`S + A - P`
- 相对重定位：`B + A`
- 段对齐约束：`p_vaddr % p_align == p_offset % p_align`

### 19.8 快速诊断清单

1. 文件类型不对 → `readelf -h` 看 `e_type`。
2. 入口不对 → 看 `e_entry` 与 `-e` / `ENTRY`。
3. 程序跑飞 → `readelf -l` 核对 `PT_LOAD` 权限与地址。
4. 全局变量初值丢 → `.data` 的 `p_filesz`/`p_memsz` 与启动搬运。
5. 动态链接失败 → `readelf -d` 看 `DT_NEEDED`、`DT_RUNPATH`，`ldd` 验证。
6. 符号找不到 → `readelf -s` / `nm -D` 确认导出与可见性。
7. 构造函数没跑 → 检查 `.init_array` 是否被 `--gc-sections` 回收。
8. 体积异常 → `size -A` 逐节排查，确认 `.bss` 未被写入文件。

---

## 20. 参考

- System V ABI / ELF gABI：<https://refspecs.linuxfoundation.org/elf/gabi4+/contents.html>
- *ELF for the ARM 64-bit Architecture (IHI 0056)*：<https://github.com/ARM-software/abi-aa>
- x86-64 psABI：<https://gitlab.com/x86-psABIs/x86-64-ABI>
- *Linkers and Loaders*（John R. Levine）
- *Computer Systems: A Programmer's Perspective*（第 7 章 链接）
- GNU Binutils 文档：<https://sourceware.org/binutils/docs/>
- glibc 动态链接器与 `ld.so(8)`
- DWARF 调试格式标准：<https://dwarfstd.org/>
