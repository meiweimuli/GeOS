# Makefile 完全指南

> 本文是纯知识性文档，与任何具体项目无关，系统讲解 GNU Make 与 Makefile 的语法、机制、惯用法、调试与陷阱。
> 阅读前提：了解命令行基本操作（`sh`、环境变量、进程退出码）。文中示例多为独立片段，运行前请按上下文补足所需的源文件与目录；§14.1 是可直接保存为 `Makefile` 的完整示例，§14.2、§14.3 为演示片段。

---

## 目录

1. [Make 是什么](#1-make-是什么)
2. [基本概念与文件结构](#2-基本概念与文件结构)
3. [规则（Rule）](#3-规则rule)
4. [变量（Variable）](#4-变量variable)
5. [自动变量](#5-自动变量)
6. [函数（Function）](#6-函数function)
7. [条件判断](#7-条件判断)
8. [包含与复用](#8-包含与复用)
9. [特殊目标（Special Targets）](#9-特殊目标special-targets)
10. [命令行、变量传递与调试](#10-命令行变量传递与调试)
11. [进阶特性](#11-进阶特性)
12. [最佳实践](#12-最佳实践)
13. [常见陷阱](#13-常见陷阱)
14. [综合示例](#14-综合示例)
15. [附录：速查表](#15-附录速查表)
16. [参考](#16-参考)

---

## 1. Make 是什么

`make` 是一个**构建自动化工具**：它读取描述文件（默认名为 `Makefile`），根据文件之间的依赖关系和时间戳，决定"哪些目标需要重新生成、用什么命令生成"，然后调用 shell 执行这些命令。

它解决三个核心问题：

1. **依赖管理**：只重新构建受影响的部分，而不是每次全量构建。
2. **流程编排**：把编译、链接、打包、测试、清理等步骤标准化为命名目标。
3. **可移植的构建描述**：同一份 `Makefile` 在 Windows（MinGW/MSYS2）、macOS、Linux 上均可运行（前提是命令本身可移植）。

### 1.1 Make 的判定逻辑

`make` 的核心算法可以概括为：

```
对每个需要更新的目标 T：
    对 T 的每个前置条件 P：
        递归地更新 P
    若 T 不存在，或存在任一 P 的时间戳比 T 新：
        执行 T 的配方（recipe）来重建 T
```

关键点：**make 比较的是文件系统时间戳（mtime），而不是文件内容**。这决定了它的所有优缺点。

### 1.2 GNU Make 与 POSIX Make

- **POSIX make**：由 POSIX 标准定义，功能有限（无函数、无 `ifeq`、无模式规则等）。
- **GNU Make**：事实标准，功能最丰富（函数、条件、模式规则、`$(eval)` 等），是本文的默认对象。
- **BSD Make（bmake）**：语法有差异（如 `.if` 而非 `ifeq`），不兼容 GNU 扩展。
- **其他**：`nmake`（MSVC）、`wmake` 等。

本文所有内容如无特别说明，均指 **GNU Make**。查看版本：

```sh
make --version
# GNU Make 4.4.1 ...
```

### 1.3 Makefile 文件的查找顺序

在目录中依次查找，使用找到的第一个：

1. `GNUmakefile`（GNU 专用，不推荐）
2. `makefile`
3. `Makefile`（最常用）

也可用 `make -f 文件名` 指定。

---

## 2. 基本概念与文件结构

### 2.1 最小示例

```make
# 注释：以 # 开头，行内 # 之后也是注释（配方行除外，见下）
hello:                # 目标（target），冒号前
	echo "Hello"      # 配方（recipe），必须以 TAB 缩进
```

> 注意：`#` 注释只在 Makefile 非配方行生效。**配方行中的 `#` 会原样传给 shell**，是否成为注释由 shell 决定（上例中 shell 把它当注释，属巧合）。

运行：

```sh
$ make hello
echo "Hello"
Hello
```

注意：make 默认会**回显**每条命令，再执行它。加 `@` 可抑制回显：

```make
hello:
	@echo "Hello"     # 只输出 Hello，不输出命令本身
```

### 2.2 Makefile 的组成元素

一份 Makefile 由以下结构组成（可任意顺序、可跨文件）：

| 元素 | 示例 | 作用 |
| --- | --- | --- |
| 显式规则 | `app: main.o` | 声明依赖与构建命令 |
| 模式规则 | `%.o: %.c` | 用模式描述一类文件的构建方式（用户自定义的隐式规则） |
| 变量定义 | `CC = gcc` | 命名并保存字符串 |
| 指令 | `include foo.mk` | 包含、条件、导出等控制语句 |
| 函数调用 | `$(wildcard *.c)` | 在展开时做文本处理 |
| 注释 | `# ...` | 说明 |

### 2.3 展开（Expansion）的两个时机

理解 make 最重要的一点：**文本在不同时刻被展开**。

- **立即展开（immediate）**：读取 Makefile 时展开，如 `:=` 的右值、条件判断。
- **延迟展开（deferred）**：执行规则时展开，如 `=` 的右值、配方中的变量引用、自动变量。

这解释了为什么 `A = $(B)` 在 `B` 之后定义也能工作，而 `A := $(B)` 不行。

注意：`$(shell)`、`$(wildcard)` 等函数本身没有固定的展开时机，它们**跟随所在文本的展开时机**：写在 `:=` 右值里会立即执行，写在 `=` 右值里则每次引用时才执行（详见 §13.5、§13.6）。

### 2.4 制表符（TAB）规则

配方行**必须以 TAB 开头**，这是 make 最容易踩的坑。若编辑器把 TAB 转成空格，make 会报：

```
Makefile:2: *** missing separator.  Stop.
```

GNU Make 3.82+ 允许用 `.RECIPEPREFIX` 改变前缀：

```make
.RECIPEPREFIX = >
all:
> echo "用 > 代替 TAB"
```

### 2.5 目标、前置条件、配方

```make
目标1 目标2: 前置条件1 前置条件2 ; 单行配方
	配方行1
	配方行2
```

- **目标**：要生成的文件名，或伪目标名（如 `clean`）。
- **前置条件**：目标所依赖的文件/目标，make 会先确保它们是最新的。
- **配方**：一组 shell 命令。**每条配方行默认在独立的 shell 中执行**，因此 `cd`、变量赋值不会跨行保留。

跨行需要同一 shell 时，用 `;` 或 `\` 续行，或使用 `.ONESHELL`：

```make
# 错误：cd 不影响下一行
bad:
	cd build
	pwd          # 仍在原目录

# 正确：写成一行
good:
	cd build && pwd
```

---

## 3. 规则（Rule）

### 3.1 显式规则

```make
main.o: main.c defs.h
	$(CC) $(CFLAGS) -c main.c -o main.o
```

### 3.2 模式规则（Pattern Rule）

用 `%` 匹配"词干（stem）"，描述一类文件如何构建：

```make
%.o: %.c
	$(CC) $(CFLAGS) -c $< -o $@
```

`%` 可匹配任意非空子串。上例中 `main.o` 的词干是 `main`，前置条件展开为 `main.c`，`$*` 即为 `main`。

### 3.3 静态模式规则（Static Pattern Rule）

目标列表明确，但用模式描述前置条件：

```make
objects = foo.o bar.o baz.o

$(objects): %.o: %.c
	$(CC) -c $(CFLAGS) $< -o $@
```

语法：`targets...: target-pattern: prereq-patterns...`。

### 3.4 隐式规则与内置规则

make 自带大量内置规则（implicit rules），例如：

```make
# 内置（简化示意）
%.o: %.c
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@
```

因此下面这样写也能编译 C 文件：

```make
app: main.o util.o
	$(CC) $^ -o $@
```

可用 `make -p` 打印所有内置规则与变量；用 `-r` 关闭内置规则，`-R` 关闭内置变量（`-R` 同时隐含 `-r`）。

### 3.5 无配方的规则（依赖声明）

只有目标与前置条件、没有配方，表示"只声明依赖关系"，或作为分组目标：

```make
# 声明依赖，构建方式交给模式规则
main.o: defs.h

# 分组：all 依赖 a 和 b，但自身不做事
all: a b
```

### 3.6 顺序前置条件（Order-Only Prerequisites）

用 `|` 分隔：这些前置条件必须先构建，但**它们的时间戳不影响目标是否重建**：

```make
# 目标目录不存在时先创建目录，但目录更新不触发重新编译
build/app.o: app.c | build
	$(CC) -c $< -o $@

build:
	mkdir -p build
```

### 3.7 双冒号规则（Double-Colon Rule）

同一目标可以用 `::` 定义多次，各自独立判断、独立执行：

```make
clean::
	rm -f *.o

clean::
	rm -f *.tmp
```

普通规则（`:`）对同一目标可以有多条：只有前置条件的多条规则会**静默合并**前置条件；若多条规则都带配方，则除最后一条外会告警（overriding recipe）。双冒号适合"多个互不相关的清理动作"。

### 3.8 多个目标与独立目标

```make
# 多个目标共享同一条配方（配方会为每个目标各执行一次）
a b c:
	echo building $@
```

GNU Make 4.3+ 引入**分组目标（grouped targets）** `&:`，配方只执行一次，同时产出所有目标：

```make
a b c &: input
	generate --all $@
```

### 3.9 默认目标

第一条规则的目标即默认目标。也可显式指定：

```make
.DEFAULT_GOAL := all
```

### 3.10 取消/追加内置后缀规则

```make
.SUFFIXES:            # 清空后缀规则列表
.SUFFIXES: .c .o      # 仅保留 .c .o
```

后缀规则（如 `.c.o:`）是模式规则的老式写法，现代应优先用 `%.o: %.c`。

---

## 4. 变量（Variable）

### 4.1 赋值运算符

| 运算符 | 名称 | 展开时机 | 说明 |
| --- | --- | --- | --- |
| `=` | 递归展开 | 使用时（延迟） | 右值原样保存，引用时再展开 |
| `:=` | 简单展开 | 定义时（立即） | 右值立即求值，结果保存 |
| `::=` | 简单展开 | 定义时 | 等价 `:=`，GNU Make 4.0+ 支持 |
| `?=` | 条件赋值 | 值延迟展开 | 仅当变量**未定义**时赋值；右值按递归变量保存 |
| `+=` | 追加 | 视原变量类型 | 对递归变量追加文本，对简单变量立即展开后追加 |
| `!=` | shell 赋值 | 定义时（立即） | 执行右侧 shell 命令，用其输出赋值，等价 `:= $(shell ...)` |

```make
A = $(B)
B = hello
# A 展开为 hello（延迟）

C := $(D)
D = world
# C 为空（定义时 D 还没值）

E ?= default
E ?= ignored     # 不会覆盖，E 仍为 default

F := a
F += b           # 立即展开 b，F = "a b"

# ?= 等价于（右值仍延迟展开）：
# ifeq ($(origin E),undefined)
# E = <value>
# endif
```

### 4.2 变量命名与取值

- 变量名可包含字母、数字、下划线、连字符等，大小写敏感。
- 引用：`$(NAME)` 或 `${NAME}`；单字符可写 `$X`。
- 变量名可由变量构造：

```make
prefix := MY_
$(prefix)VAR := 1     # 定义 MY_VAR = 1
```

取消定义可用 `undefine`：

```make
undefine VAR          # 删除变量 VAR（GNU Make 3.82+）
```

### 4.3 未定义变量与 `$`

```make
$(UNDEFINED)          # 展开为空字符串
$$                    # 展开为单个 $，用于传给 shell（如 shell 变量）
$$HOME                # 传给 shell，shell 展开为家目录
```

### 4.4 覆盖与优先级

赋值来源优先级（从高到低，默认情况）：

1. 命令行：`make CFLAGS=-O2`（最高，除非 Makefile 中用 `override`）
2. Makefile 中的 `override` 赋值
3. Makefile 普通赋值
4. 环境变量
5. make 内置默认值

即默认 **Makefile 会覆盖环境变量**；仅当加了 `-e` 选项时，环境变量才升到 Makefile 普通赋值之上（但仍低于命令行）。`-e` 时环境变量的 `$(origin)` 返回 `environment override`。

```make
# 强制覆盖命令行传入的值
override CFLAGS += -Wall
```

### 4.5 多行变量（`define` / `endef`）

```make
define USAGE
Usage:
  make build   构建
  make clean   清理
endef

help:
	@echo "$(USAGE)"
```

### 4.6 变量导出（`export` / `unexport`）

配方运行的 shell 只继承被导出的变量。默认：命令行变量与已存在于环境的变量会被导出。

```make
export PATH := $(PATH):/opt/bin
export CFLAGS
unexport SECRET
```

`export` 单独一行表示导出所有变量（`.EXPORT_ALL_VARIABLES` 同理）。

### 4.7 目标专属变量（Target-Specific Variable）

```make
debug: CFLAGS += -g -DDEBUG
debug: app
```

`debug` 目标及其所有前置条件在构建时会看到追加的 `CFLAGS`。

模式专属变量（Pattern-Specific）：

```make
%.o: CFLAGS += -fPIC
```

### 4.8 常用内置变量

| 变量 | 默认值 | 含义 |
| --- | --- | --- |
| `CC` | `cc` | C 编译器 |
| `CXX` | `g++` | C++ 编译器 |
| `CPP` | `$(CC) -E` | 预处理器 |
| `AS` | `as` | 汇编器 |
| `AR` | `ar` | 静态库归档器 |
| `ARFLAGS` | `rv` | `ar` 选项 |
| `RM` | `rm -f` | 删除命令 |
| `CFLAGS` | 空 | C 编译选项 |
| `CPPFLAGS` | 空 | 预处理选项（`-I`、`-D`） |
| `CXXFLAGS` | 空 | C++ 编译选项 |
| `LDFLAGS` | 空 | 链接选项（`-L`） |
| `LDLIBS` | 空 | 链接库（`-l`） |
| `SHELL` | `/bin/sh` | 配方使用的 shell |

> `LD`、`PREFIX` 等并非 GNU Make 内置变量，而是 Autotools 等构建系统的**约定变量**，使用前需自行定义。

### 4.9 特殊内置变量

| 变量 | 含义 |
| --- | --- |
| `$(CURDIR)` | 当前工作目录绝对路径 |
| `$(MAKEFILE_LIST)` | 已读取的 Makefile 列表（含 include） |
| `$(MAKECMDGOALS)` | 命令行指定的目标列表 |
| `$(MAKELEVEL)` | 递归调用层级（顶层为 0） |
| `$(MAKE)` | make 可执行文件名 |
| `$(MAKEFLAGS)` | 当前生效的选项字符串 |
| `$(.DEFAULT_GOAL)` | 当前默认目标（可赋值修改） |
| `$(.RECIPEPREFIX)` | 当前配方行前缀，默认为空（空即表示 TAB，可赋值修改） |
| `$(.VARIABLES)` | 所有已定义变量名列表 |
| `$(MAKE_VERSION)` | make 版本号 |
| `$(MAKE_HOST)` | 运行 make 的主机信息 |
| `$(VPATH)` | 搜索路径 |

---

## 5. 自动变量

自动变量只在**配方**（以及部分上下文）中可用，代表当前规则的各个部分：

| 变量 | 含义 |
| --- | --- |
| `$@` | 目标文件名 |
| `$<` | 第一个前置条件 |
| `$^` | 所有前置条件（去重，空格分隔） |
| `$+` | 所有前置条件（保留重复） |
| `$?` | 所有比目标新的前置条件 |
| `$*` | 模式规则中匹配的词干（stem）；显式规则中为去掉已知后缀的目标名 |
| `$%` | 归档成员名（`.a` 中的成员） |
| `$\|` | 所有顺序前置条件（order-only） |

### 5.1 D/F 变体

对多数自动变量，可加 `D`（目录部分）或 `F`（文件名部分）：

```make
$(@D)    # 目标的目录部分（不含结尾 /）
$(@F)    # 目标的文件名部分
$(<D) $(<F)
$(*D) $(*F)
$(^D) $(^F)
$(+D) $(+F)
$(?D) $(?F)
$(%D) $(%F)
```

### 5.2 示例

```make
app: main.o util.o
	@echo "目标=$@"
	@echo "首个前置=$<"
	@echo "全部前置=$^"
	@echo "更新的前置=$?"
	$(CC) $^ -o $@
```

若 `util.o` 比 `app` 新、`main.o` 不是，则 `$?` 为 `util.o`。

---

## 6. 函数（Function）

函数调用语法：`$(函数名 参数1,参数2,...)`，参数以逗号分隔。函数在**展开时**求值（即写在哪段文本里，就跟随那段文本的展开时机）。

### 6.1 文本处理函数

| 函数 | 作用 | 示例 |
| --- | --- | --- |
| `$(subst from,to,text)` | 字符串替换 | `$(subst .c,.o,a.c)` → `a.o` |
| `$(patsubst pattern,repl,text)` | 模式替换（`%`） | `$(patsubst %.c,%.o,a.c b.c)` → `a.o b.o` |
| `$(strip text)` | 去首尾空白、压缩中间空白 | `$(strip  a   b )` → `a b` |
| `$(findstring find,text)` | 找到返回 `find`，否则空 | `$(findstring a,cat)` → `a` |
| `$(filter pats,text)` | 保留匹配的单词 | `$(filter %.c,a.c b.h)` → `a.c` |
| `$(filter-out pats,text)` | 剔除匹配的单词 | `$(filter-out %.c,a.c b.h)` → `b.h` |
| `$(sort list)` | 排序并去重 | `$(sort b a b)` → `a b` |
| `$(word n,text)` | 第 n 个单词（从 1 开始） | `$(word 2,a b c)` → `b` |
| `$(wordlist s,e,text)` | 第 s..e 个单词 | `$(wordlist 2,3,a b c d)` → `b c` |
| `$(words text)` | 单词个数 | `$(words a b c)` → `3` |
| `$(firstword text)` | 第一个单词 | `$(firstword a b)` → `a` |
| `$(lastword text)` | 最后一个单词 | `$(lastword a b)` → `b` |

### 6.2 文件名函数

| 函数 | 作用 | 示例 |
| --- | --- | --- |
| `$(dir names)` | 目录部分 | `$(dir src/a.c)` → `src/` |
| `$(notdir names)` | 文件名部分 | `$(notdir src/a.c)` → `a.c` |
| `$(suffix names)` | 后缀 | `$(suffix a.c)` → `.c` |
| `$(basename names)` | 去后缀 | `$(basename a.c)` → `a` |
| `$(addsuffix suf,names)` | 加后缀 | `$(addsuffix .o,a b)` → `a.o b.o` |
| `$(addprefix pre,names)` | 加前缀 | `$(addprefix src/,a.c)` → `src/a.c` |
| `$(join l1,l2)` | 逐词拼接 | `$(join a b,1 2)` → `a1 b2` |
| `$(wildcard pattern)` | 通配匹配存在的文件 | `$(wildcard *.c)` |
| `$(realpath names)` | 规范化为绝对路径 | `$(realpath ./a.c)` |
| `$(abspath names)` | 转绝对路径（不解析符号链接） | `$(abspath ../a.c)` |

### 6.3 控制流函数

| 函数 | 作用 |
| --- | --- |
| `$(if cond,then[,else])` | cond 非空则 then，否则 else |
| `$(or a,b,...)` | 返回第一个非空参数 |
| `$(and a,b,...)` | 全非空则返回最后一个，否则空 |
| `$(foreach var,list,text)` | 对 list 每个单词设置 var 并展开 text |
| `$(call var,arg1,...)` | 调用变量为函数，函数体内用 `$(1)`、`$(2)`… 取参（个数不限），`$(0)` 为被调用变量名 |
| `$(eval text)` | 把 text 作为 Makefile 文本解析（可生成规则） |
| `$(value var)` | 变量未展开的原始值 |
| `$(origin var)` | 变量来源：`undefined`/`default`/`environment`/`environment override`/`file`/`command line`/`override`/`automatic` |
| `$(flavor var)` | 变量类型：`undefined`/`recursive`/`simple` |

### 6.4 环境与输出函数

| 函数 | 作用 |
| --- | --- |
| `$(shell cmd)` | 执行 shell 命令并返回标准输出（换行变空格） |
| `$(file op file[,text])` | 读写文件，如 `$(file >out.txt,内容)` 写、`$(file <in.txt)` 读（GNU Make 4.0+） |
| `$(error msg)` | 打印错误并终止 make |
| `$(warning msg)` | 打印警告，继续 |
| `$(info msg)` | 打印信息，继续 |

### 6.5 函数组合示例

```make
.PHONY: all
all: app

SRCS := $(wildcard src/*.c)
OBJS := $(patsubst src/%.c,build/%.o,$(SRCS))
DEPS := $(OBJS:.o=.d)          # 另一种去后缀写法

app: $(OBJS)
	$(CC) $^ -o $@

build/%.o: src/%.c
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -MMD -MP -c $< -o $@

-include $(DEPS)
```

### 6.6 `$(foreach)` 与 `$(call)`

```make
# 遍历
DIRS := a b c
$(foreach d,$(DIRS),$(info 目录: $(d)))

# 自定义函数
reverse = $(2) $(1)
SWAP := $(call reverse,hello,world)   # "world hello"

# 递归展开 + call 可实现"映射"
make_dir = $(addprefix build/,$(1))
RESULT := $(call make_dir,foo bar)    # build/foo build/bar
```

### 6.7 `$(eval)` 生成规则

```make
MODULES := core net ui
define make_module_rule
$(1)_objs := $(patsubst %.c,%.o,$(wildcard $(1)/*.c))
$(1): $$($(1)_objs)
	$(CC) $$^ -o $$@
endef

$(foreach m,$(MODULES),$(eval $(call make_module_rule,$(m))))
```

注意 `eval` 参数中的 `$` 需要按需转义（`$$` 表示交给 eval 后再展开）。

---

## 7. 条件判断

条件在**读取 Makefile 时**求值，因此不能依赖配方运行时的结果。

```make
ifeq ($(OS),Windows_NT)
    EXE := .exe
else
    EXE :=
endif

ifneq ($(DEBUG),)
    CFLAGS += -g -O0
else
    CFLAGS += -O2
endif

ifdef VERBOSE
    Q :=
else
    Q := @
endif

ifndef PREFIX
    PREFIX := /usr/local
endif
```

- `ifeq`/`ifneq` 支持两种写法：括号式 `ifeq (a,b)` 与引号式 `ifeq "a" "b"`（单双引号可混用，如 `ifeq 'a' "b"`）。
- `ifdef VAR` 判断变量**是否有非空值**（注意：`VAR =` 定义为空时 `ifdef` 为假）。
- 支持 `else ifeq (...)` 链式写法。
- 条件块可以嵌套。

---

## 8. 包含与复用

### 8.1 `include`

```make
include config.mk
include $(wildcard deps/*.d)
```

- 找不到文件时**报错终止**。
- `-include`（或 `sinclude`）找不到时**静默忽略**，常用于可选的自动依赖文件。

### 8.2 递归调用 make（Recursive Make）

```make
SUBDIRS := lib app

.PHONY: all $(SUBDIRS)
all: $(SUBDIRS)

$(SUBDIRS):
	$(MAKE) -C $@        # 进入子目录构建

clean:
	$(MAKE) -C lib clean
	$(MAKE) -C app clean
```

要点：

- 必须用 `$(MAKE)` 而非字面 `make`，以便传递选项、支持 `-n` 等。
- `$(MAKE)` 出现的配方行会被特殊对待：即使 `-n`（dry-run）也会真的执行，且 `-t`、`-q` 也照常递归。
- `-C dir` 切换目录。
- GNU Make 通过 jobserver 机制让 `-j` 贯穿子 make（该机制很早就已支持），所以**可以**跨目录并行；递归 make 的真正缺点是跨目录依赖关系不透明、易漏声明依赖，大规模项目可考虑**非递归 make**（一个 Makefile 管全部）或生成式构建（如 CMake 生成 Makefile）。

### 8.3 命令行目标下传

```make
$(SUBDIRS):
	$(MAKE) -C $@ $(MAKECMDGOALS)
```

注意：当命令行目标恰好与子目录同名时（如 `make lib`），会把 `lib` 原样传给子 make，若子目录没有该目标就会报错，需配合过滤或判断使用。

### 8.4 `MAKEFLAGS` 与 `-j` 传播

`MAKEFLAGS` 会自动包含 `-j` 等选项并通过环境传给子 make（前提是用了 `$(MAKE)`），因此 `make -j8` 能贯穿递归构建。

---

## 9. 特殊目标（Special Targets）

| 目标 | 作用 |
| --- | --- |
| `.PHONY` | 声明伪目标，总是执行，且不做隐式规则查找 |
| `.SUFFIXES` | 定义后缀规则列表 |
| `.DEFAULT` | 找不到规则时执行的配方 |
| `.PRECIOUS` | 保护列出的目标，使其在 make 被中断或作为中间文件时不被自动删除 |
| `.INTERMEDIATE` | 把文件标记为中间产物（自动删除） |
| `.SECONDARY` | 中间产物，但**不**自动删除 |
| `.SECONDEXPANSION` | 开启前置条件的二次展开（可用自动变量） |
| `.DELETE_ON_ERROR` | 配方失败时删除半成品目标（强烈推荐） |
| `.IGNORE` | 忽略配方错误（等价全局 `-i`） |
| `.SILENT` | 不回显配方（等价全局 `-s`） |
| `.NOTPARALLEL` | 禁用并行（或对指定目标禁用） |
| `.ONESHELL` | 所有配方行在同一 shell 中执行 |
| `.EXPORT_ALL_VARIABLES` | 导出所有变量 |
| `.POSIX` | 以 POSIX 模式运行 |

> 注意：`.DEFAULT_GOAL`、`.RECIPEPREFIX`、`.VARIABLES` 等名字虽然也以 `.` 开头，但它们是特殊**变量**而非特殊目标，见 §4.9。

### 9.1 `.PHONY` 的正确用法

```make
.PHONY: all clean test install

all: app

clean:
	$(RM) -r build

test: all
	./app --test
```

若不声明 `.PHONY`，当目录中恰好存在名为 `clean` 的文件时，`make clean` 会认为"已是最新"而不执行。

### 9.2 `.DELETE_ON_ERROR`

默认情况下，若某条配方执行到一半失败，半成品目标会残留，下次 make 可能误判为"已完成"。开启后自动删除：

```make
.DELETE_ON_ERROR:
```

### 9.3 `.SECONDEXPANSION`

允许前置条件在二次展开时使用自动变量，实现"每个目标动态依赖"：

```make
.SECONDEXPANSION:
main.o: $$(main_DEPS)
```

---

## 10. 命令行、变量传递与调试

### 10.1 常用选项

| 选项 | 含义 |
| --- | --- |
| `-f FILE` | 指定 Makefile |
| `-C DIR` | 先切换到目录 |
| `-j [N]` | 并行执行 N 个任务（无 N 则不限制） |
| `-k` | 出错后继续构建其他目标 |
| `-i` | 忽略所有命令错误 |
| `-s` | 静默（不回显） |
| `-n` | 只打印命令，不执行（dry-run） |
| `-t` | 把目标标记为已更新（touch），不执行配方 |
| `-q` | 静默询问模式：有需更新的目标返回 1，否则 0 |
| `-B` | 无条件重建（忽略时间戳） |
| `-r` | 禁用内置规则 |
| `-R` | 禁用内置变量 |
| `-e` | 环境变量优先于 Makefile 变量 |
| `-p` | 打印数据库（规则、变量）后执行 |
| `-d` | 打印大量调试信息 |
| `--warn-undefined-variables` | 引用未定义变量时告警 |
| `-o FILE` | 认为 FILE 很旧，不作为更新依据 |
| `-W FILE` | 假装 FILE 已修改 |

### 10.2 变量传递

```sh
make CFLAGS="-O2 -Wall"          # 命令行赋值，覆盖 Makefile 中的 CFLAGS
make DEBUG=1                     # 常用于开关

# -e 让环境变量优先于 Makefile 普通赋值（但命令行赋值仍最高）
CFLAGS="-O2" make -e
export CFLAGS="-O2"; make -e
```

在 Makefile 内读取命令行目标：

```make
ifeq ($(MAKECMDGOALS),clean)
    # 当目标是 clean 时
endif
```

### 10.3 调试技巧

1. **打印变量**：

```make
$(info SRCS = $(SRCS))
$(warning CFLAGS = $(CFLAGS))
```

2. **查看某变量来源**：

```make
$(info origin CFLAGS = $(origin CFLAGS))
$(info flavor SRCS = $(flavor SRCS))
```

3. **打印规则数据库**：

```sh
make -p -n > make-db.txt 2>&1
# 搜索 "SRCS =" 或 "# Not a target"
```

4. **只打印不执行**：`make -n target`，配合 `less` 检查将要执行的命令。

5. **追踪为什么重建**：`make --debug=v target`（verbose 级会打印 `Must remake target ...`）。`--debug=m` 只用于 Makefile 读取/重生成调试。

6. **`--trace`**：逐条打印配方及其来源，适合定位隐式规则：

```sh
make --trace
```

7. **`remake` 工具**：GDB 风格调试 makefile（第三方）。

### 10.4 返回码

- `0`：成功。
- `2`：出错（编译失败、找不到规则等）。
- `1`：`make -q` 下表示"需要更新"。

---

## 11. 进阶特性

### 11.1 VPATH 与 `vpath`

当源文件不在当前目录时，make 可到指定目录搜索前置条件：

```make
VPATH = src:include

# 或更精细地按模式指定
vpath %.c src
vpath %.h include
vpath %.c test
```

注意：VPATH 只影响**查找前置条件**，不会改变 `$@` 的路径。

### 11.2 二次展开（`.SECONDEXPANSION`）

```make
.SECONDEXPANSION:
main.o: $$(main_DEPS) $$(EXTRA_DEPS)
```

首次展开把 `$$` 变成 `$`，二次展开时解析 `$(main_DEPS)`，此时可包含自动变量如 `$$@`。

### 11.3 自动生成依赖（`-MMD -MP`）

编译器可输出 `.d` 文件，让头文件变化也触发重编译：

```make
CFLAGS += -MMD -MP
-include $(OBJS:.o=.d)
```

- `-MMD`：生成 `.d`，只含用户头文件（`-MD` 含系统头文件）。
- `-MP`：为每个头文件生成空目标，避免头文件被删除后报错。

### 11.4 归档成员与 `ar`

```make
libfoo.a: foo.o bar.o
	$(AR) $(ARFLAGS) $@ $^
```

`$%` 表示归档成员名，`$@` 为 `.a` 文件本身。

### 11.5 并行构建与顺序

```sh
make -j$(nproc)                       # Linux（coreutils）
make -j$(sysctl -n hw.ncpu)           # macOS
make -j                               # 不限制并发数
```

并行时若规则间存在隐含依赖却未声明，可能出错。用 `.NOTPARALLEL` 局部禁用，或正确声明依赖。

### 11.6 命令前缀修饰符

| 前缀 | 作用 |
| --- | --- |
| `@` | 不回显该命令 |
| `-` | 忽略该命令的错误 |
| `+` | 即使 `-n`/`-t`/`-q` 也执行（用于递归 `$(MAKE)`） |

可组合，如 `@-cmd`。

### 11.7 自定义函数与 `define`

```make
# 递归变量 + call 实现函数
upper = $(subst a,A,$(subst b,B,$(subst c,C,$(1))))
X := $(call upper,abc)     # ABC

# define 可带参数
define compile
$(CC) $(CFLAGS) -c $(1) -o $(2)
endef
```

`define` 还可以定义"罐头配方（canned recipe）"，配合 `$(call)` 复用一段配方：

```make
define run-and-report
@echo ">> $(1)"
$(1)
endef

test:
	$(call run-and-report,./app --test)
```

### 11.8 `.ONESHELL`

让整条规则的配方在同一个 shell 中执行，保留 `cd`、局部变量：

```make
.ONESHELL:
all:
	cd build
	pwd
```

可配合 `SHELL := /bin/bash` 与 `.SHELLFLAGS := -eu -o pipefail -c` 提升健壮性。注意 `pipefail` 是 bash 特性，若 `SHELL` 仍是默认的 `/bin/sh`（dash 等）会报错，因此二者需同时设置。

### 11.9 递归变量的性能问题

递归变量每次引用都重新展开，复杂项目可能变慢；可用 `:=` 固化。`$(eval)` 与 `$(shell)` 也会增加启动开销。

### 11.10 条件式包含与平台检测

```make
UNAME_S := $(shell uname -s)
ifeq ($(UNAME_S),Darwin)
    SHARED_EXT := dylib
    SHARED_FLAG := -dynamiclib
else ifeq ($(UNAME_S),Linux)
    SHARED_EXT := so
    SHARED_FLAG := -shared
endif
```

### 11.11 Makefile 自身的重生成

make 读完 Makefile 后，会把它当作普通目标来更新：若某条规则能重新生成某个被 `include` 的文件（或 Makefile 自身），make 会先执行该规则，再**从头重新读取**整个 Makefile。这是"配置变化自动重配置"的基础：

```make
config.mk: config.in
	./configure --output=$@

include config.mk
```

若 `config.in` 比 `config.mk` 新，make 先重建 `config.mk`，然后重新读取（`$(MAKE_RESTARTS)` 会递增，可用来判断是否发生了重启）。`GNUmakefile` 等也可用 `Makefile: Makefile.in` 触发自动重生成。

---

## 12. 最佳实践

1. **声明 `.PHONY`**：所有非文件目标（`all`、`clean`、`test`、`install`…）。
2. **开启 `.DELETE_ON_ERROR`**：避免半成品污染增量构建。
3. **用 `:=` 而非 `=`**：除非确实需要延迟展开，立即展开更可预测、更快。
4. **优先模式规则**：`%.o: %.c` 而非逐个写死。
5. **自动生成头文件依赖**：`-MMD -MP` + `-include`。
6. **变量命名**：内部变量可用 `_` 前缀或 `PROJECT_` 前缀避免与环境变量冲突。
7. **提供 `all`、`clean`、`install`、`test`、`help`**：符合用户直觉。
8. **`clean` 要彻底但安全**：用 `$(RM)`，避免误删；不要 `rm -rf /` 之类。
9. **不要在配方里硬编码路径**：用变量（`$(BINDIR)`）。
10. **`-Wall -Wextra` 只是编译选项**，构建系统本身要"零告警"。
11. **避免 shell 特有语法**：配方默认 `/bin/sh`，`[[ ]]`、数组等是 bash 扩展。
12. **`@` 与 `-` 谨慎使用**：隐藏错误（`-`）会让问题更难发现。
13. **大项目考虑非递归 make 或生成器**（CMake/Meson/Ninja），不要滥用递归 make。
14. **为可读性分组**：用注释标题、空行、`##` 帮助系统。
15. **写 `help` 目标**：

```make
help: ## 显示帮助
	@grep -E '^[a-zA-Z_-]+:.*## .*$$' $(MAKEFILE_LIST) | \
	 awk 'BEGIN{FS=":.*## "}{printf "  \033[36m%-15s\033[0m %s\n",$$1,$$2}'
```

---

## 13. 常见陷阱

### 13.1 空格 vs TAB

```
Makefile:5: *** missing separator.  Stop.
```

配方行必须是 TAB。解决：设置编辑器、用 `.RECIPEPREFIX`、或 `cat -A Makefile` 检查（`^I` 为 TAB）。

### 13.2 每条配方行是独立 shell

```make
bad:
	export FOO=bar
	echo $$FOO        # 空！两个 shell
```

解决：合并为一行（`;` 或 `&&`），或 `.ONESHELL`。

### 13.3 `=` 与 `:=` 混淆

```make
CFLAGS = -O2
CFLAGS += -g          # 递归变量：追加文本
# 若之后修改 CFLAGS 的依赖项，+= 的结果可能"意外变化"
```

### 13.4 `$` 转义

配方中要传给 shell 的 `$` 必须写成 `$$`：

```make
all:
	@for f in *.c; do echo "$$f"; done
```

### 13.5 `$(shell)` 的执行时机

`$(shell ...)` 在**包含它的文本被展开时**执行：写在 `:=` 右值（读取期）就立即执行一次；写在递归变量里，则每次引用该变量都会重新执行：

```make
NOW = $(shell date)       # 每次引用都执行 date
NOW := $(shell date)      # 只执行一次，推荐
```

### 13.6 通配符展开时机

```make
SRCS = *.c                # 只是字面字符串 "*.c"，make 不会在此通配
SRCS := $(wildcard *.c)   # 用 wildcard 函数显式展开，推荐
```

make 只对**目标与前置条件**中的通配符做展开；配方中的 `*.c` 由 shell 展开；`$(info $(SRCS))` 这类引用不会展开 `*`。

### 13.7 隐式规则"意外生效"

若存在 `foo.c`，`make foo` 会自动编译，即使你没写规则。用 `-r` 关闭，或确保目标名不与源文件冲突。

### 13.8 `.PHONY` 缺失导致的"不执行"

目录中存在与目标同名的文件时，伪目标被当作文件跳过。

### 13.9 并行构建的竞态

`-j` 下多个配方写同一文件会损坏输出；共享目录创建也要用 `mkdir -p`（幂等）。

### 13.10 递归 make 的变量与目录问题

子 make 的 `$(CURDIR)` 是子目录；`$(MAKEFILE_LIST)` 是子 make 的列表；顶层变量若要下传需 `export` 或用命令行传递。

### 13.11 删除中间文件的意外

make 会自动删除"中间产物"（链式隐式规则的中间文件）。要保留用 `.SECONDARY` 或 `.PRECIOUS`。

### 13.12 变量名中的空格与尾随空白

```make
FOO = bar     
# FOO 的值是 "bar     "（行尾空格原样保留，注释前的空白也算值的一部分）
STRIPPED := $(strip $(FOO))   # 清理首尾空白
```

尾随空格会进入变量值，导致 `-I` 之类路径出错。用 `$(strip)` 清理。

### 13.13 `ifdef` 的语义

`ifdef FOO` 判断的是"变量值非空"，而非"变量是否定义"。`FOO =` 时 `ifdef FOO` 为假。

### 13.14 `include` 缺失文件

`include missing.mk` 直接报错；自动依赖应使用 `-include`。

### 13.15 `all` 作为默认目标被覆盖

若第一条规则不是 `all`，默认目标就不是 `all`；显式 `.DEFAULT_GOAL := all` 更稳。

---

## 14. 综合示例

### 14.1 一个中等规模的 C 项目

```make
# ===== 基本设置 =====
.DEFAULT_GOAL := all
.DELETE_ON_ERROR:
.PHONY: all clean test help

CC      := cc
CFLAGS  := -std=c11 -Wall -Wextra -O2 -MMD -MP
LDFLAGS :=
LDLIBS  := -lm

SRCDIR  := src
BUILDDIR:= build
BIN     := $(BUILDDIR)/app

SRCS := $(wildcard $(SRCDIR)/*.c)
OBJS := $(patsubst $(SRCDIR)/%.c,$(BUILDDIR)/%.o,$(SRCS))
DEPS := $(OBJS:.o=.d)

# ===== 构建 =====
all: $(BIN)

$(BIN): $(OBJS)
	@mkdir -p $(@D)
	$(CC) $(LDFLAGS) $^ -o $@ $(LDLIBS)

$(BUILDDIR)/%.o: $(SRCDIR)/%.c
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -c $< -o $@

# ===== 清理 =====
clean:
	$(RM) -r $(BUILDDIR)

# ===== 测试 =====
test: $(BIN)
	$(BIN) --test

# ===== 帮助 =====
help: ## 显示帮助
	@grep -E '^[a-zA-Z_-]+:.*## .*$$' $(MAKEFILE_LIST) | \
	 awk 'BEGIN{FS=":.*## "}{printf "  %-12s %s\n",$$1,$$2}'

-include $(DEPS)
```

### 14.2 多平台共享库

```make
UNAME_S := $(shell uname -s)

ifeq ($(UNAME_S),Darwin)
    SO_EXT   := dylib
    SO_FLAGS := -dynamiclib
else
    SO_EXT   := so
    SO_FLAGS := -shared
endif

LIB := libfoo.$(SO_EXT)

.PHONY: all clean
all: $(LIB)

$(LIB): foo.o
	$(CC) $(SO_FLAGS) $^ -o $@

%.o: %.c
	$(CC) $(CFLAGS) -fPIC -c $< -o $@

clean:
	$(RM) *.o $(LIB)
```

### 14.3 带条件调试开关

```make
DEBUG ?= 0

ifeq ($(DEBUG),1)
    CFLAGS += -g -O0 -DDEBUG
else
    CFLAGS += -O2 -DNDEBUG
endif

app: app.c
	$(CC) $(CFLAGS) $< -o $@
```

用法：`make DEBUG=1`。

---

## 15. 附录：速查表

### 15.1 赋值运算符

| 写法 | 展开时机 | 典型用途 |
| --- | --- | --- |
| `=` | 使用时 | 需要延迟/引用其他变量 |
| `:=` | 定义时 | 大多数场景，推荐 |
| `?=` | 定义时判断、值延迟展开 | 提供默认值 |
| `+=` | 视情况 | 追加选项 |
| `!=` | 定义时 | `VAR != cmd` 等价 `VAR := $(shell cmd)` |

### 15.2 自动变量

| 变量 | 含义 |
| --- | --- |
| `$@` | 目标 |
| `$<` | 第一个前置 |
| `$^` | 全部前置（去重） |
| `$+` | 全部前置（含重复） |
| `$?` | 比目标新的前置 |
| `$*` | 词干 |
| `$%` | 归档成员 |
| `$\|` | 顺序前置 |

### 15.3 常用函数

| 分类 | 函数 |
| --- | --- |
| 文本 | `subst` `patsubst` `strip` `findstring` `filter` `filter-out` `sort` `word` `wordlist` `words` `firstword` `lastword` |
| 文件名 | `dir` `notdir` `suffix` `basename` `addsuffix` `addprefix` `join` `wildcard` `realpath` `abspath` |
| 控制 | `if` `or` `and` `foreach` `call` `eval` `value` `origin` `flavor` |
| 环境 | `shell` `error` `warning` `info` |

### 15.4 常用特殊目标

`.PHONY` `.DEFAULT` `.DEFAULT_GOAL` `.DELETE_ON_ERROR` `.ONESHELL` `.SECONDEXPANSION` `.NOTPARALLEL` `.SILENT` `.IGNORE` `.PRECIOUS` `.SECONDARY` `.INTERMEDIATE` `.RECIPEPREFIX` `.EXPORT_ALL_VARIABLES` `.POSIX`

> 其中 `.DEFAULT_GOAL`、`.RECIPEPREFIX` 是特殊**变量**（§4.9），列在此处便于检索。

### 15.5 常用命令行选项

`-f -C -j -k -i -s -n -t -q -B -r -R -e -p -d -O --trace --warn-undefined-variables`

### 15.6 快速诊断清单

1. `missing separator` → 配方行不是 TAB。
2. 命令没执行 → 目标文件比前置新，或忘了 `.PHONY`。
3. 变量为空 → `=` 与 `:=` 时机、或未 `export` 给子 make。
4. `$` 被吃掉 → shell 变量要写 `$$`。
5. 头文件改动不重编 → 未用 `-MMD -MP` + `-include`。
6. 并行出错 → 依赖未声明或共享输出。
7. 改了 Makefile 不重建 → 依赖里没把 Makefile 本身列为前置。

---

## 16. 参考

- GNU Make 官方手册：<https://www.gnu.org/software/make/manual/>
- POSIX `make` 规范：<https://pubs.opengroup.org/onlinepubs/9699919799/utilities/make.html>
- *Managing Projects with GNU Make*（O'Reilly）
