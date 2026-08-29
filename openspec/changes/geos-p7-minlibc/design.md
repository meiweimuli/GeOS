## Context

GeOS Phase 6（geos-p6-userland）交付用户态地基：ABI 初始栈、execve 传参、FPU、brk、copy_from_user、sys_call_table、负 errno。用户程序目前只能通过 `raw_syscall`（内联汇编）裸调内核。本 change 实现 A2：自写最小 C 库，让用户程序以普通 C 编写。内核接口已齐备，本 change 几乎全在用户侧（`user/`），内核仅在演示发现缺口时小改。

相关既有物：
- `phase5/kernel.c raw_syscall`（内联汇编 svc 封装，P7 将把它下移到 libc 层，用户程序不再需要它）。
- P6 内核：`SYS_WRITE/GETPID/EXIT/FORK/EXECVE/WAIT/BRK` 已入 sys_call_table，负 errno 返回。
- P6 初始栈：`argc/argv/envp/auxv` 已按 AAPCS64 构造。
- 现有 user 程序嵌入流程：`user_exec.S → objcopy → user_elf.h/c（C 数组）`，Makefile 有 `regen-user`。
- 教学约束：所有代码逐行中文讲解（Phase 7 文档）。

## Goals / Non-Goals

**Goals:**
- 用户程序 `#include "mini.h"` 后能用 `printf/malloc/strlen/exit` 编译运行。
- crt0 正确衔接 P6 初始栈与 main；errno 语义落实；构建流程可复用。
- 演示程序覆盖：printf、参数、malloc、浮点、崩溃。

**Non-Goals:**
- 不做完整 C99 库（无文件 I/O——fopen 属 P8；无 long double/宽字符；无 locale；无线程）。
- 不做 stdout 缓冲/fstat（无缓冲直写即可，行缓冲可后补）。
- 不做 P8 的 VFS/文件读取。
- 不改内核设计（仅可能小补 syscall）。

## Decisions

### D1: 库按单头文件 + 多 .c 组织
`mini.h`（声明 + errno 定义）+ `mini_crt0.S` + `mini_syscall.c` + `mini_string.c` + `mini_stdio.c` + `mini_stdlib.c`，编译为 `libmini.a`。
- **替代**：把一切塞进单个 .c。弃：不利于讲解分层与后续扩展（P8 加文件 I/O）。

### D2: crt0 双职责：衔接栈 + 清 BSS
`_start`：`ldr w0,[sp]` 读 argc、`add x1,sp,#8` 得 argv → 清 `.bss`（链接脚本暴露 `__bss_start/__bss_end`）→ `bl main` → `mov x0,x0; bl exit`。
- **替代**：依赖内核清零。弃：内核不保证用户 BSS 已零（P6 只构造栈，不扫用户 BSS）；crt0 清零是 libc 本分。

### D3: syscall 层一处集中
`mini_syscall.S` 提供 `long syscall(long n, long a0, a1, a2, a3)`（`svc #0`，x8=号）；C wrapper 在 `mini_syscall.c` 统一写"`ret<0 → errno=-ret, return -1`"。
- **替代**：每个 wrapper 内联汇编。弃：重复且易错；集中一处是 P7 教学点（调用约定 + errno 契约）。

### D4: printf 无缓冲直写
`vsnprintf` 先格式化到栈上缓冲（含 `snprintf` 长度截断），`printf` 直接 `write(1, buf, len)`。
- **替代**：带 FILE 缓冲的 stdio。弃：P8 前无文件概念，缓冲机制属 P8 范畴；无缓冲最简单且演示足够。

### D5: malloc 用 brk 空闲链表（复用内核 heap 思路）
每个块 `{size, next, free}`，首次适配 + 过大分裂 + free 合并，块数据 8 字节对齐；`calloc` 用 `memset 0`；`realloc` 扩大/换块。
- **替代**：朴素 bump allocator。弃：无 free 的 bump 会让演示程序内存耗尽；空闲链表与内核 `heap.c` 思路一致，教学连贯。

### D6: 构建流程沿用嵌入，但抽到 `user/` 子目录
`user/Makefile`：crt0 + libc + 每个演示程序 → 各自 `user_*.elf` → `objcopy` 为 bin → 合并生成 `user_elf.h/c`（内核引用）。内核 exec 仍读嵌入数组（P8 换 VFS 路径源）。
- **替代**：逐个手写 asm 嵌入。弃：手写 asm 正是 P7 要消灭的。

## Risks / Trade-offs

- **[内核接口缺口]** → 演示程序是探针；发现缺 syscall（如 kill 供 abort）时在本 change 内小补并记录。
- **[用户程序与内核同用 aarch64-elf 工具链，符号冲突]** → 用户程序独立链接（`user.ld`，`-Ttext`），不与内核符号表混合。
- **[单页用户栈放 argv/envp 有限]** → 演示程序参数短小；P6 已定此限，P8 扩多页。
- **[printf 格式集有限]** → 明确 Non-Goal，文档列出支持子集。

## Migration Plan

在 phase6 目录基础上拷贝为 phase7，新增 `user/` 构建体系与演示程序；内核目录基本不动。演示程序经 user_elf 嵌入（沿用 regen-user 思路扩展为多程序）。

## Open Questions

- 无（D2 中"内核是否清用户 BSS"已在 D2 决策为 crt0 自清，无需内核改动）。
