# GeOS Phase 7 详解：最小 C 库（libmini）

> Phase 6 让用户程序"能跑"，但每个演示程序都要用 `geos.h` 里的内联汇编裸调 `svc`。
> Phase 7 交付 **A2 决策**：一个自写的极简 C 库（libmini），让用户程序写
> `printf("hello %d", n)`、`malloc`、`strlen`、`exit` 就能编译运行。
>
> 对应《操作系统》里：C 运行时启动（crt0）、系统调用 ABI 与 errno 契约、
> printf 格式化、堆分配器（空闲链表）、字符串库、用户态静态链接与嵌入。

---

## 0. 与 phase6 的差异

| 维度 | phase6 | phase7（本阶段） | 原因 |
|------|--------|-------------------|------|
| 用户程序写法 | `#include "geos.h"`，`geos_syscall()` 内联汇编 | `#include "mini.h"`，`printf/malloc/strlen/exit` | 消灭裸 `svc` |
| 启动 | `user/crt0.S`：只把 `argc/argv` 传给 main，main 返回后硬编码 `exit(0)` | `user/mini_crt0.S`：读 argc/argv → **清 BSS** → `main` → `exit(main 返回值)` | libc 本分；支持 `errno` 等全局变量 |
| 系统调用层 | 每个程序各自 `geos_syscall` | `mini_syscall.S`（裸 `svc`）+ `mini_syscall.c`（wrapper + errno） | 一处集中，契约统一 |
| errno | 无 | 内核负值 → `errno = -ret; return -1` | POSIX 语义 |
| 输出 | `geos_putstr/putdec/puthex` | `printf/vsnprintf/snprintf/puts/putchar`（`%d %u %x %p %s %c %%` + 宽度） | 真 C 写法 |
| 字符串 | 无（手写循环） | `strlen/strcmp/strncmp/strcpy/memcpy/memset/memmove` | 标准语义 |
| 堆 | 裸 `SYS_BRK` 演示 | `malloc/free/calloc/realloc`（brk 空闲链表，8B 对齐） | 可复用内存 |
| 构建 | `user/*.c` 各自编译，crt0 单独 | `libmini.a` 静态库；每个演示 `main.o + libmini.a` → ELF | 分层、可扩展 |
| 嵌入 | `tools/regen_user.py` 列 3 个程序 | 扩为 5 个；数组名对应 `execve` 查找键 | 演示面更全 |
| 内核 | 4 个演示进程 | 6 个演示进程；`find_prog` 名字表更新 | 仅启动与查表改动 |
| 演示 | `hello-args/crash/float` | `hello/args/malloc-test/crash/float` | 覆盖 libc 能力 |

> phase7 内核行为**没有改设计**：异常隔离、fork/exec/wait、FPU、brk、copy_from_user
> 全部沿用 phase6。演示过程中没有发现缺失的系统调用（`abort` 用 `exit(134)` 表达），
> 因此任务 6.2 的结论是"无需补内核 syscall"。

---

## 1. 文件清单（`diff -rq phase6/ phase7/`，排除构建产物与嵌入数组）

新增：
```
user/Makefile
user/mini.h
user/mini_crt0.S
user/mini_syscall.S
user/mini_syscall.c
user/mini_string.c
user/mini_stdio.c
user/mini_stdlib.c
user/hello.c
user/args.c
user/malloc-test.c
```

修改：
```
Makefile
kernel.c
proc.c
tools/regen_user.py
user/user.ld
user/crash.c
user/float.c
```

删除（被 libmini 取代）：
```
user/crt0.S
user/geos.h
user/hello-args.c
```

生成（不逐行讲解，脚本见 §14）：
```
user_elf.c / user_elf.h
```

下面每个新增/修改的源文件都有对应的逐行讲解代码块。

---

## 2. `user/Makefile`：crt0 + libc → libmini.a；每个演示 → ELF

```make
    # 用户态编译：允许浮点（与内核的 -mgeneral-regs-only 相反）。
    # -fno-builtin：禁止编译器把 strlen/memcpy 等换成内建调用，确保链接到我们自己的实现。
UCFLAGS  := -g -std=gnu99 -ffreestanding -O0 -Wall -Wextra -fno-builtin
UASFLAGS := -g
ULDFLAGS := -T user.ld -z max-page-size=4096 -ffreestanding -nostdlib

    # 库目标：crt0 也进归档；链接时 user.ld 的 ENTRY(_start) 会把 mini_crt0.o 拉进来。
    # 注意 mini_syscall.S 与 mini_syscall.c 不能都叫 mini_syscall.o，故显式改名。
LIB_OBJS := mini_crt0.o mini_syscall_asm.o mini_syscall_c.o mini_string.o mini_stdio.o mini_stdlib.o

PROGS := hello.elf args.elf malloc-test.elf crash.elf float.elf
```

- `-fno-builtin` 是 freestanding 自写 libc 的关键：否则 GCC 可能把
  `strlen("abc")` 直接折叠成常数、或把 `memcpy` 识别成内建函数，
  链接期行为就与"我们自己实现"不一致。
- 静态库中的 `mini_crt0.o` 由链接脚本 `ENTRY(_start)` 触发拉取：
  `_start` 是未定义符号 → 归档成员被选中。这样演示程序的链接命令只写
  `main.o -lmini` 即可。

```make
    # 每个演示程序：main 目标文件 + crt0/libmini（静态链接），链接脚本固定 0x400000
%.elf: %.c libmini.a user.ld mini.h
	$(CC) $(UCFLAGS) -c $< -o $*.o
	$(LD) $(ULDFLAGS) $*.o -L. -lmini -lgcc -o $@
```

- `-z max-page-size=4096`：AArch64 默认按 64KB 对齐 PT_LOAD，小演示会在 ELF
  里留下大空洞；嵌入内核的字节数组会白白变大。
- 用户程序独立链接（自己的 `user.ld`、`-nostdlib`），不会与内核符号表混在一起。

---

## 3. `user/user.ld`：0x400000、BSS 边界符号

```ld
ENTRY(_start)

SECTIONS {
    . = 0x400000;                 /* 用户虚拟地址起点：必须与内核 USER 约定一致 */
    .text   : { *(.text*) }       /* 代码 */
    .rodata : { *(.rodata*) }     /* 只读数据（printf 的格式串/数字表在这里） */
    .data   : { *(.data*) }       /* 已初始化可写数据 */
    . = ALIGN(16);                /* BSS 起点 16 字节对齐，crt0 按字节清零也快 */
    __bss_start = .;              /* crt0 清零区间的起点符号 */
    .bss    : { *(.bss*) *(COMMON) }  /* 未初始化全局/静态变量（含 errno） */
    . = ALIGN(16);
    __bss_end = .;                /* 清零区间的终点符号（不含） */
}
```

- `*(COMMON)` 不能漏：`-fcommon` 风格下的 tentative definition 会落到 COMMON 段。
- `__bss_start/__bss_end` 是普通符号，crt0 用 `adrp/add :lo12:` 取地址。
- 用户栈由内核映射在 `0x410000`，堆由 `brk` 从 `0x420000` 起，二者都不在 ELF 里。

---

## 4. `user/mini.h`：类型、errno、系统调用号与全部声明

```c
typedef unsigned long size_t;   /* AArch64 LP64：指针/长整型 64 位 */
typedef long ssize_t;
#include <stdarg.h>             /* freestanding 也有编译器内置 stdarg.h */

#define SYS_WRITE   64          /* 与内核 syscall.h 完全一致 */
#define SYS_EXIT    93
#define SYS_GETPID  172
#define SYS_BRK     214
#define SYS_FORK    220
#define SYS_EXECVE  221
#define SYS_WAIT    260

#define ENOENT  2
#define EBADF   9
#define ECHILD  10
#define ENOMEM  12
#define EFAULT  14
#define EINVAL  22
#define ENOSYS  38

extern int errno;               /* 定义在 mini_syscall.c 的 .bss，crt0 清零 */
```

- 系统调用号与内核 `phase7/syscall.h` 必须一致；这是用户/内核之间的 ABI 契约。
- `errno` 是普通全局变量：它依赖 crt0 清 BSS，否则第一次失败前可能是脏值。

---

## 5. `user/mini_crt0.S`：argc/argv → 清 BSS → main → exit

```asm
_start:
    mov  x19, sp              /* x19（callee-saved）= 初始栈指针；跨 bl main 不会丢 */
    adrp x0, __bss_start      /* x0 = .bss 起始页基址（页对齐的 PC 相对寻址） */
    add  x0, x0, :lo12:__bss_start  /* 补上页内偏移，得到精确地址 */
    adrp x1, __bss_end        /* x1 = .bss 结束页基址 */
    add  x1, x1, :lo12:__bss_end    /* 补页内偏移 */
1:  cmp  x0, x1              /* 还没清到结尾？ */
    b.hs 2f                   /* x0 >= x1 → 清完了，跳到 2 */
    strb wzr, [x0], #1        /* *x0 = 0（wzr 恒零），然后 x0++ */
    b    1b                   /* 继续下一个字节 */
2:  ldr  w0, [x19]           /* x0 = argc = *(int*)初始 sp（w0 写零扩展进 x0） */
    add  x1, x19, #8          /* x1 = argv 数组首地址 = sp + 8（跳过 argc 那个 8 字节槽） */
    bl   main                 /* main(argc, argv)，返回值在 w0/x0 */
    bl   exit                 /* exit(main(...))：正常返回路径统一走 exit */
```

- 先保存 `sp` 到 `x19`：清 BSS 会破坏 `x0/x1`，之后还要重新读 argc/argv。
- `ldr w0, [x19]` 用 32 位读：内核按 `unsigned long` 写了 8 字节，但 C 的 `argc`
  是 `int`，低 32 位即可（AArch64 小端）。
- BSS 清零是 libc 职责：内核只构造初始栈、按 ELF PT_LOAD 映射，**不保证**用户 BSS 为零
  （虽然本内核 `alloc_page` 会清零，但不能依赖实现细节）。

---

## 6. `user/mini_syscall.S`：唯一一处裸 `svc`

```asm
syscall:
    mov  x8, x0               /* x8 = n（第 1 个 C 参数 → 调用号寄存器） */
    mov  x0, x1               /* x0 = a0（第 2 个 C 参数 → 内核第 1 参数） */
    mov  x1, x2               /* x1 = a1 */
    mov  x2, x3               /* x2 = a2 */
    mov  x3, x4               /* x3 = a3（当前内核未用，先搬好，方便 P8 扩展） */
    svc  #0                   /* 陷入 EL1；异常返回后 x0 = 内核返回值（负值表示 -errno） */
    ret                       /* 返回 C 调用者；x0 即 syscall() 的返回值 */
```

- 用户程序里所有系统调用最终都汇到这一个 `svc` 指令；wrapper 只做参数搬运和 errno。
- 为什么函数签名是 `syscall(n, a0, a1, a2, a3)` 而不是 C 可变参数：汇编桩需要固定
  的寄存器映射，可变参数在汇编里解析代价高；固定 4 参数覆盖本项目内核接口足够。

---

## 7. `user/mini_syscall.c`：errno 契约

```c
int errno;   /* 全局错误码：位于 .bss，crt0 在 main 之前清零 */

    /* 统一的返回值翻译：所有 wrapper 都过这里，避免每处重复判断 */
static long set_errno(long ret) {
    if (ret < 0) {
        errno = (int)(-ret);   /* 内核负值取绝对值存入 errno */
        return -1;             /* POSIX 约定：失败返回 -1 */
    }
    return ret;                /* 成功：原样返回（可能是字节数、pid、brk 等） */
}

long write(int fd, const void *buf, size_t count) {
    return set_errno(syscall(SYS_WRITE, (long)fd, (long)buf, (long)count, 0));
}

void *brk(void *addr) {
    long r = set_errno(syscall(SYS_BRK, (long)addr, 0, 0, 0));
    return (void *)r;   /* 失败时 r 就是 -1（(void*)-1） */
}

void exit(int status) {
    syscall(SYS_EXIT, (long)status, 0, 0, 0);
    for (;;) {}   /* 理论上到不了；防止内核 bug 时继续往下跑 */
}

void abort(void) {
    exit(134);    /* 本阶段无信号，用 128+SIGABRT 的退出码表达异常终止 */
}
```

- 负 errno 是内核与用户之间的约定（P6 定），这里把它翻译成 POSIX 的
  "失败返回 -1 + 设置 errno"，上层代码才可移植。
- `syscall()` 本身**不**改 errno：它是裸封装；只有带类型的 wrapper 才翻译。
- `brk` 失败返回 `(void*)-1`，与标准 `sbrk` 语义一致；`malloc` 据此判断失败。

---

## 8. `user/mini_string.c`：标准语义的逐字节实现

```c
size_t strlen(const char *s) {
    size_t n = 0;
    while (s[n]) n++;   /* 逐字节扫描，遇到 NUL 停止 */
    return n;
}

int strcmp(const char *a, const char *b) {
    while (*a && *a == *b) { a++; b++; }   /* 相同且未到结尾就继续 */
    return (int)(unsigned char)*a - (int)(unsigned char)*b;  /* 第一处不同（或 NUL） */
}

int strncmp(const char *a, const char *b, size_t n) {
    while (n && *a && *a == *b) { a++; b++; n--; }  /* 每次消耗一个字节预算 */
    if (n == 0) return 0;                            /* 预算用完 → 相等 */
    return (int)(unsigned char)*a - (int)(unsigned char)*b;
}

void *memmove(void *dst, const void *src, size_t n) {
    if (d == s || n == 0) return dst;   /* 原地/空操作 */
    if (d < s) {
        for (size_t i = 0; i < n; i++) d[i] = s[i];      /* 目标在前：正向安全 */
    } else {
        for (size_t i = n; i > 0; i--) d[i - 1] = s[i - 1];  /* 目标在后：反向安全 */
    }
    return dst;
}
```

- 比较必须转 `unsigned char`：`char` 是否有符号由实现定义，直接相减在
  非 ASCII 字节上会得到相反的大小关系。
- `memmove` 的重叠方向判断是本文件唯一"有技巧"的地方：
  `dst < src` 正向复制不会覆盖尚未读取的源；`dst > src` 必须反向。
- `memcpy` 不检查重叠（标准语义），重叠时行为未定义——需要重叠就用 `memmove`。

---

## 9. `user/mini_stdio.c`：无缓冲 printf

### 9.1 输出游标：永远计数，空间不足只截断

```c
struct out {
    char  *buf;
    size_t cap;
    size_t len;
};

static void out_ch(struct out *o, char c) {
    if (o->cap > 0 && o->len + 1 < o->cap) o->buf[o->len] = c;  /* 留 1 字节给 NUL */
    o->len++;                                                   /* 返回值用"本应长度" */
}
```

- `vsnprintf` 的返回值是"如果空间足够会写多少字节"（不含 NUL），因此 `len`
  必须无条件递增；只有真正落盘受 `cap` 限制。
- `cap - 1` 留给结尾 NUL，保证任何情况下字符串可安全打印。

### 9.2 数字格式化：符号 / 前缀 / 宽度 / 对齐

```c
static void out_num(struct out *o, unsigned long val, unsigned base,
                    int neg, const char *prefix,
                    size_t width, int left, int zero) {
    char tmp[32];
    int  n = 0;
    const char *digits = "0123456789abcdef";
    if (val == 0) tmp[n++] = '0';
    while (val) { digits[val % base]; val /= base; }   /* 实际实现见源码 */
    size_t total = (neg ? 1 : 0) + plen + (size_t)n;   /* 本段字符数 */

    if (!left && !zero) out_repeat(o, ' ', width > total ? width - total : 0);
    if (neg) out_ch(o, '-');                            /* 负号最先 */
    for (size_t i = 0; i < plen; i++) out_ch(o, prefix[i]);
    if (zero && !left && width > total) out_repeat(o, '0', width - total);
    for (int i = n - 1; i >= 0; i--) out_ch(o, tmp[i]); /* 逆序缓冲 → 正序输出 */
    if (left) out_repeat(o, ' ', width > total ? width - total : 0);
}
```

- 数字先逆序进 `tmp`（取模低位在前），再反向输出。
- `%08x` 的零要补在符号/前缀之后：`-000123` / `0x0000beef`，所以分两段补。
- 宽度不含 NUL；`left` 时空格补在右边。

### 9.3 解析循环与支持的子集

```c
int vsnprintf(char *buf, size_t cap, const char *fmt, va_list ap) {
    struct out o = { buf, cap, 0 };
    for (const char *p = fmt; *p; p++) {
        if (*p != '%') { out_ch(&o, *p); continue; }
        p++;
        int left = 0, zero = 0;
        size_t width = 0;
        if (*p == '-') { left = 1; p++; }
        if (*p == '0') { zero = 1; p++; }
        while (*p >= '0' && *p <= '9') { width = width * 10 + (*p - '0'); p++; }
        switch (*p) {
        case '%': out_ch(&o, '%'); break;
        case 'c': /* char：整型提升后按 int 取 */
        case 's': /* 字符串：strlen + 宽度填充 */
        case 'd': /* int → 有符号十进制，负数取绝对值并标记 neg */
        case 'u': /* unsigned int → 无符号十进制 */
        case 'x': /* unsigned int → 小写十六进制 */
        case 'p': /* void* → "0x" + unsigned long 十六进制 */
        default:  out_ch(&o, '%'); out_ch(&o, *p); break;
        }
    }
    if (o.cap > 0) o.buf[(o.len < o.cap) ? o.len : o.cap - 1] = '\0';
    return (int)o.len;
}
```

- `%d` 取 `int`、`%u/%x` 取 `unsigned int`、`%p` 取 `void*`：
  varargs 的整型提升规则决定了不能统一按 `long` 取，否则在小端栈上会读错位。
- 未支持的转换（如 `%f`）原样输出 `%f`，便于演示时发现"不在子集内"。
- 结尾 NUL 的写法同时处理"未截断"与"已截断"两种情况。

### 9.4 printf 先格式化到栈缓冲，再一次性 write

```c
int printf(const char *fmt, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);

    size_t out = (n < 0) ? 0 : (size_t)n;
    if (out > sizeof(buf) - 1) out = sizeof(buf) - 1;
    if (out) write(1, buf, out);
    return n;
}
```

- 无缓冲（D4 决策）：P7 还没有 VFS/FILE，直接 `write(1, ...)` 最简单。
- 512 字节栈缓冲对演示足够；超长输出截断，`printf` 仍返回未截断长度。

---

## 10. `user/mini_stdlib.c`：基于 brk 的空闲链表 malloc

### 10.1 块头与堆增长

```c
typedef struct block {
    size_t        size;    /* 数据区字节数 */
    struct block *next;    /* 下一块（地址递增） */
    size_t        free;    /* 1=空闲，0=已分配 */
} block_t;

static block_t *head;
static unsigned long heap_top;

static block_t *grow(size_t need) {
    if (heap_top == 0) {                 /* 首次分配：查询当前断点作为堆起点 */
        void *b = brk(0);
        if (b == (void *)-1) return 0;
        heap_top = (unsigned long)b;
    }
    unsigned long want = (heap_top + need + 15) & ~15UL;  /* 16 字节对齐 */
    if (brk((void *)want) == (void *)-1) return 0;         /* 内核按页映射新区域 */
    block_t *b = (block_t *)heap_top;
    b->size = (want - heap_top) - HDR_SIZE;
    b->next = 0; b->free = 1;
    /* 追加到链表尾部（地址递增），这里省略遍历代码 */
    heap_top = want;
    return b;
}
```

- 块头 24 字节（3×8），数据区自然 8 字节对齐。
- `brk` 是页粒度：请求 `want` 后内核把 `[旧 top, want)` 的整页映射出来；
  多要的尾部空间成为块的一部分，避免每次 `malloc` 都发一次 syscall。
- 链表按地址递增是后续"向后合并"的前提。

### 10.2 malloc：首次适配 + 分裂

```c
void *malloc(size_t size) {
    if (size == 0) size = 1;             /* malloc(0) 返回唯一可 free 的指针 */
    size = (size + 7) & ~(size_t)7;      /* 数据区 8 字节对齐 */

    for (block_t *b = head; b; b = b->next) {          /* 首次适配 */
        if (!b->free || b->size < size) continue;
        if (b->size >= size + HDR_SIZE + 8) {          /* 剩余够放"头+8B"才分裂 */
            block_t *n = (block_t *)((char *)b + HDR_SIZE + size);
            n->size = b->size - size - HDR_SIZE;
            n->free = 1; n->next = b->next;
            b->next = n; b->size = size;
        }
        b->free = 0;
        return (char *)b + HDR_SIZE;
    }

    block_t *nb = grow(HDR_SIZE + size); /* 没有合适块：向 brk 要新内存 */
    if (!nb) return 0;
    nb->free = 0;
    return (char *)nb + HDR_SIZE;
}
```

- 分裂阈值 `size + HDR_SIZE + 8`：若剩余空间连一个块头加 8 字节都不够，
  就不分裂，整块给调用者，避免产生无法再使用的碎片。
- 返回 `(char*)b + HDR_SIZE` 即数据区首地址；`free` 时反向减回去。

### 10.3 free / calloc / realloc / atoi

```c
void free(void *ptr) {
    if (!ptr) return;                            /* free(NULL) 合法 */
    block_t *b = (block_t *)((char *)ptr - HDR_SIZE);
    b->free = 1;
    for (block_t *p = head; p; p = p->next) {    /* 向后合并相邻空闲块 */
        while (p->free && p->next && p->next->free) {
            p->size += HDR_SIZE + p->next->size;
            p->next = p->next->next;
        }
    }
}

void *calloc(size_t nmemb, size_t size) {
    if (size && nmemb > (size_t)-1 / size) {     /* 乘法溢出保护 */
        errno = ENOMEM;
        return 0;
    }
    void *p = malloc(nmemb * size);
    if (p) memset(p, 0, nmemb * size);           /* calloc 语义：清零 */
    return p;
}

void *realloc(void *ptr, size_t size) {
    if (!ptr) return malloc(size);
    if (size == 0) { free(ptr); return 0; }
    block_t *b = (block_t *)((char *)ptr - HDR_SIZE);
    size = (size + 7) & ~(size_t)7;
    if (b->size >= size) return ptr;             /* 原块够大：原地复用 */
    void *np = malloc(size);
    if (!np) return 0;
    memcpy(np, ptr, b->size);                    /* 只拷贝旧数据区 */
    free(ptr);
    return np;
}
```

- 只做"向后合并"：链表按地址递增，空闲块与后一块合并即可，
  多轮 free 后仍能收敛；更复杂的双向合并不是教学必需。
- `realloc` 缩小也原地返回（标准允许），避免无谓搬移。
- `atoi` 只处理可选符号 + 十进制数字，遇到非数字停止。

---

## 11. 演示程序（全部只用 `mini.h`，无裸 syscall）

### 11.1 `user/hello.c`：printf + argv + strlen

```c
int main(int argc, char *argv[]) {
    printf("hello: argc=%d\n", argc);
    for (int i = 0; i < argc; i++)
        printf("hello: argv[%d]=%s\n", i, argv[i]);
    printf("hello: strlen(\"GeOS\")=%u\n", (unsigned)strlen("GeOS"));
    for (;;) {
        printf("[hello] alive pid=%d\n", getpid());
        for (volatile long i = 0; i < 3000000; i++) {}
    }
}
```

### 11.2 `user/args.c`：参数、字符串、errno、格式子集

```c
int c1 = strcmp("geos", "geos");          /* 0 */
int c2 = strncmp("phase7", "phase6", 6);  /* '7'-'6' = 1 */
char buf[16];
strcpy(buf, "abcdef");
memmove(buf + 2, buf, 4);                 /* 重叠搬移 → "ababcd" */

long br = write(1, (void *)0xffff0000UL, 10);
printf("args: bad write ret=%d errno=%d (expect -1/14)\n", (int)br, errno);

char sb[16];
int sn = snprintf(sb, sizeof(sb), "%08x-%s", 0xabc, "toolong");
printf("args: snprintf n=%d s=%s (n 为未截断长度)\n", sn, sb);
```

- 坏指针经内核 `copy_from_user` 返回 `-EFAULT`；wrapper 翻译成 `-1/errno=14`。
- `snprintf` 的返回值 16 是"本应长度"，缓冲区只有 15 个字符 + NUL。

### 11.3 `user/malloc-test.c`：分配/复用/清零/扩容

```c
unsigned char *a = malloc(64);
unsigned char *b = malloc(128);
memset(a, 0xA5, 64);
memset(b, 0x5A, 128);
free(a);
unsigned char *c = malloc(32);            /* 首次适配应复用 a 的地址 */
check(c == a, "free block reuse");

unsigned int *d = calloc(8, sizeof(unsigned int));  /* 必须全零 */
char *e = malloc(16);
strcpy(e, "hello");
e = realloc(e, 128);                     /* 扩容后内容保留 */
check(strcmp(e, "hello") == 0, "realloc keeps data");
```

- 每轮再申请 16 块、填模式、全部释放，计数打印 `failures`，用长时间运行
  暴露越界/复用错误。

### 11.4 `user/crash.c`：用户 fault 不拖垮内核

```c
int main(int argc, char *argv[]) {
    printf("[crash] pid=%d about to deref NULL...\n", getpid());
    volatile int *p = (volatile int *)0;
    *p = 42;                               /* EL0 Data Abort（FAR=0）→ 内核杀进程 */
    printf("[crash] survived?!\n");
    return 1;
}
```

### 11.5 `user/float.c`：EL0 浮点（用户态允许 FP）

```c
int seed = 1;
if (argc > 1) seed = atoi(argv[1]);      /* 走 libc atoi */
double acc = seed * 1.5 + 0.5;
printf("[float] pid=%d seed=%d acc0=%d\n", getpid(), seed, (int)acc);
for (;;) {
    acc = acc * 1.0000001 + 0.0000005;
    iter++;
    if ((iter % 3000000) == 0)
        printf("[float] iter=%d acc~%d\n", (int)iter, (int)acc);
}
```

---

## 12. 内核侧改动：只改"启动谁"与"按名字查谁"

### 12.1 `kernel.c`：六个 libmini 演示进程

```c
    static const char *hello_argv[]  = {"hello", "libmini", 0};
    static const char *args_argv[]   = {"args", "alpha", "beta", 0};
    static const char *malloc_argv[] = {"malloc-test", 0};
    static const char *crash_argv[]  = {"crash", 0};
    static const char *float1_argv[] = {"float", "1", 0};
    static const char *float2_argv[] = {"float", "2", 0};
    thread_create_user(prog_hello, prog_hello_len, hello_argv);
    thread_create_user(prog_args, prog_args_len, args_argv);
    thread_create_user(prog_malloc_test, prog_malloc_test_len, malloc_argv);
    thread_create_user(prog_crash, prog_crash_len, crash_argv);
    thread_create_user(prog_float, prog_float_len, float1_argv);
    thread_create_user(prog_float, prog_float_len, float2_argv);
```

- 每个 `thread_create_user` 都新建独立页表/用户栈/FP 现场，ELF 由 `elf_load` 映射。
- argv 字符串是内核侧 `.rodata` 指针，`build_user_stack` 会复制进用户栈。

### 12.2 `proc.c`：`find_prog` 名字表

```c
static const unsigned char *find_prog(const char *name, unsigned int *len_out) {
    if (!name || str_eq(name, "hello"))       { *len_out = prog_hello_len; return prog_hello; }
    if (str_eq(name, "args"))                 { *len_out = prog_args_len; return prog_args; }
    if (str_eq(name, "malloc-test") ||
        str_eq(name, "malloc_test"))          { *len_out = prog_malloc_test_len; return prog_malloc_test; }
    if (str_eq(name, "crash"))                { *len_out = prog_crash_len; return prog_crash; }
    if (str_eq(name, "float"))                { *len_out = prog_float_len; return prog_float; }
    return 0;
}
```

- 查找键与 `tools/regen_user.py` 的 ENTRIES、`kernel.c` 的 argv[0] 三处必须一致。
- `malloc-test` 带连字符，同时接受下划线别名，避免演示程序里写错。

---

## 13. `tools/regen_user.py`：五个 ELF → C 数组

```python
ENTRIES = [
    ("hello",       "user/hello.elf",       "hello"),
    ("args",        "user/args.elf",        "args"),
    ("malloc_test", "user/malloc-test.elf", "malloc-test"),
    ("crash",       "user/crash.elf",       "crash"),
    ("float",       "user/float.elf",       "float"),
]

for cname, path, _exec_name in ENTRIES:
    data = pathlib.Path(path).read_bytes()
    h_lines.append(f"extern unsigned char prog_{cname}[];")
    h_lines.append(f"extern unsigned int prog_{cname}_len;")
    c_lines.append(f"unsigned char prog_{cname}[] = {{{','.join(hex(b) for b in data)}}};")
    c_lines.append(f"unsigned int prog_{cname}_len = {len(data)};")
```

- C 标识符不能带 `-`，所以 `malloc-test.elf` → `prog_malloc_test`；
  真正的 exec 查找名仍是 `malloc-test`（见 proc.c）。
- 顶层 Makefile 用 `user_elf.stamp` 保证 `.c/.h` 同一次生成、且内核所有 `.o`
  在编译前都能看到 `prog_*` 声明。

### 13.1 顶层 `Makefile`：用户态构建与嵌入的衔接

```make
USER_PROGS := user/hello.elf user/args.elf user/malloc-test.elf user/crash.elf user/float.elf
USER_SRCS  := $(wildcard user/*.c user/*.S user/*.h) user/user.ld user/Makefile
USER_STAMP := user/.stamp

    # 用户源码任意变化 → 子 make 重建库与全部 ELF，然后落 stamp
$(USER_STAMP): $(USER_SRCS)
	$(MAKE) -C user
	touch $@

    # ELF 缺失（例如手工删过）时补跑子 make
$(USER_PROGS): $(USER_STAMP)
	@test -f $@ || $(MAKE) -C user

    # ELF → user_elf.c/h；用 stamp 让两个产物一次生成
user_elf.stamp: $(USER_PROGS) tools/regen_user.py
	python3 tools/regen_user.py
	touch $@

user_elf.c user_elf.h: user_elf.stamp
	@test -f $@ || python3 tools/regen_user.py

    # 内核所有 .o 都能看到 user_elf.h 的 prog_* 声明
$(OBJS): user_elf.h
```

- 若让每个 `.elf` 各自直接触发 `$(MAKE) -C user`，一次构建会重复进入子 make；
  stamp 把"是否已构建"折叠成一个时间戳。
- `$(OBJS): user_elf.h` 解决并行构建的顺序问题：`proc.o/kernel.o` 编译时
  `user_elf.h` 可能尚未生成，先声明依赖即可。
- `clean` 同时清理 `user/` 下的 `.o/.elf/libmini.a` 与两层 stamp。

---

## 14. 编译与运行

### Windows (PowerShell / CMD)
```powershell
# 在 phase7 目录
make
qemu-system-aarch64 -M virt -cpu cortex-a53 -nographic -kernel kernel.bin
```

### macOS / Linux
```bash
# 在 phase7 目录
make
# 后台运行并定时结束（macOS 无 timeout）
qemu-system-aarch64 -M virt -cpu cortex-a53 -nographic -kernel kernel.bin &
QPID=$!; sleep 12; kill $QPID
```

只重建用户库与演示程序：
```bash
make -C user
make            # 顶层会重新生成 user_elf.c 并重链内核
```

调试（可选）：
```bash
make qemugdb    # QEMU 停住并监听 :1234
# 另一个终端：aarch64-elf-gdb kernel.elf
#   (gdb) target remote :1234
```

---

## 15. 真实 QEMU 输出（`make && qemu`，节选）

```
Hello GeOS Phase 7!
mm: RAM [0x40000000 - 0x48000000] size=128 MB
mm: kernel_end=0x402b9000 free_pages=32071
mmu: enabled (identity map RAM + UART)
heap: ready
elf: load vaddr=0x400000 filesz=4915 memsz=4932
elf: load vaddr=0x400000 filesz=5539 memsz=5556
elf: load vaddr=0x400000 filesz=7659 memsz=7688
elf: load vaddr=0x400000 filesz=4755 memsz=4772
elf: load vaddr=0x400000 filesz=6499 memsz=6536
elf: load vaddr=0x400000 filesz=6499 memsz=6536
libmini demo processes created
minimal libc ready
hello: argc=2
hello: argv[0]=hello
hello: argv[1]=libmini
hello: strlen("GeOS")=4
[hello] alive pid=1
args: argc=3
args: argv[0]=args (len=4)
args: argv[1]=alpha (len=5)
args: argv[2]=beta (len=4)
args: strcmp=0 strncmp=1
args: memmove result=ababcd
args: bad write ret=-1 errno=14 (expect -1/14)
args: unknown syscall ret=-38 (raw syscall, no errno)
args: fmt d=-42 u=3000000000 x=beef p=0x1234 c=Z %
args: snprintf n=16 s=00000abc-toolon (n 为未截断长度)
malloc-test: start pid=3
malloc-test: a=0x420018 b=0x420078
malloc-test: c=0x420018 (expect reuse of a)
malloc-test: calloc d=0x420118
malloc-test: realloc e=0x420158 content=hello
[crash] pid=4 about to deref NULL...
!!! User fault PID=4 PC=0x400030 FAR=0x0 EC=0x24 !!!
!!! killing process 4, kernel keeps running
[float] pid=5 seed=1 acc0=2
[float] iter=3000000 acc~4
[float] iter=6000000 acc~7
[float] pid=6 seed=2 acc0=3
[float] iter=3000000 acc~6
[float] iter=6000000 acc~10
[malloc-test] round=10000 failures=0
[malloc-test] round=20000 failures=0
[args] alive pid=2
[hello] alive pid=1
```

要点对应：
- `hello/args` 证明 crt0 的 argc/argv 与 printf/string 正确；
- `bad write ret=-1 errno=14` 证明 errno 契约；
- `malloc-test` 的地址 `a==c` 证明空闲块复用，`failures=0` 证明长时间分配不破坏数据；
- `[crash]` 后的 `User fault ... killing process 4` 证明 P6 的用户 fault 隔离仍生效；
- 两个 `[float]` 种子不同、迭代独立，证明 FP 现场未串。

---

## 16. 已知限制

- printf 只支持 `%d %u %x %p %s %c %%` 与宽度；不支持 `%ld/%f/精度/长度修饰`。
- 无输出缓冲、无 `FILE`、无文件 I/O——属于 P8（VFS）范围。
- malloc 只向后合并，不做更复杂的最优适配；单进程堆上限受 `brk` 区域（0x420000 起）限制。
- 用户栈仍是单页（P6 约定），argv/envp 过长会被内核截断（`MAX_ARG_LEN`）。
- 用户 ELF 嵌入数组包含调试节（`-g`），内核镜像偏大；调试友好优先，后续可 strip。
