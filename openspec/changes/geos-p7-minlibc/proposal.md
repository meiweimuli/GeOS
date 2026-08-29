## Why

Phase 6（geos-p6-userland）建立了用户态执行地基：用户 fault 杀进程、ABI 初始栈、execve 传参、FPU、brk 堆、安全参数拷贝、syscall 表。但用户程序仍只能通过内联汇编裸调 syscall——每写一个功能都要重复 `svc` 封装。"跑真程序"的下一站是：写 `printf("hello %d", n)`、`malloc`、`strlen` 就能编译运行的 C 程序。为此需要一个**自写的极简 C 库**（A2 决策），覆盖 crt0 启动、系统调用桩、格式化输出、堆分配、字符串操作，全部由本项目自己实现、逐行讲解。

## What Changes

- 新增 `user/` 目录作为用户态构建体系：`crt0.S`、`libmini`（最小 libc 的编译目标）、用户程序、统一 Makefile/链接脚本。
- `crt0.S`：`_start` 读 `argc/argv`（吃 P6 的 ABI 初始栈）→ 清 `.bss` → `main(argc, argv)` → `exit(main(...))`。
- syscall 层：`syscall()` 通用封装 + 每系统调用 C wrapper（write/brk/getpid/kill/exit…），`ret<0 → errno=-ret, return -1`（接 P6 负 errno 约定）。
- `string.h`：strlen/strcmp/strcpy/memcpy/memset/memmove 等。
- `stdio` 最小：putchar/puts/printf/snprintf/vsnprintf（`%d%u%x%p%s%c`），先无缓冲直写 write。
- `stdlib` 最小：malloc/free/calloc/realloc（基于 brk 的空闲链表）、atoi、exit、abort。
- 演示程序：hello.c（printf+argv）、malloc-test.c、crash.c、float.c、args.c——全部经 libc 而非裸 syscall。

## Capabilities

### New Capabilities
- `geos-userlib`: 用户侧最小 C 库——程序入口启动（crt0）、系统调用封装与 errno、格式化输出、堆分配、字符串操作，以及使用该库的用户程序构建流程。这是与内核能力 `geos-kernel` 相对的用户态能力。

### Modified Capabilities
- `geos-kernel`: 新增 Phase 7（最小 C 库的用户态需求）需求——内核 SHALL 支持以该 libc 编译的程序运行（含 exec 传参后 argc/argv 可读、brk 供 malloc、write 供 printf、exit 收尾）。delta spec 追加到 `openspec/specs/geos-kernel/spec.md`。

## Impact

- **代码**（基于 phase6）：
  - 新增 `user/` 构建体系：`crt0.S`、`mini_stdio.c`、`mini_stdlib.c`、`mini_string.c`、`mini_syscall.c`、`mini.h`、`user.ld`、`Makefile`、`user_elf.h/c`（嵌入演示程序）。
  - `kernel.c`/`proc.c`/`syscall.c`：除已具备的接口外，基本无需内核改动（P6 已铺好）；若演示发现缺口（如缺失 syscall），小量补齐。
- **约定**：errno 语义在用户侧落实（P6 内核负值 → 用户 errno）；printf 无缓冲直写（行缓冲可后补，无需 fstat）。
- **约束延续**：所有新代码必须附逐行中文讲解文档（Phase 7 文档）；Phase 6 需求 `geos-kernel` 的 delta 在本 change 中续写。
