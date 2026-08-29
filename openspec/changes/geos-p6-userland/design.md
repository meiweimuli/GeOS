## Context

GeOS 已完成 Phase 0–5（见归档 `2026-08-30-geos-kernel-build`），phase5 提供 fork/exec/wait，但用户程序仍是手写汇编、无启动参数、无 FPU、无堆、用户 fault 直接 `while(1){}` 死机（`phase5/kernel.c handle_exception`）。本 design 覆盖 Phase 6：用户态执行地基。北向标是"跑真程序"（aarch64-elf-gcc 编译 freestanding C 程序），教学约束延续：所有代码逐行中文讲解。

现有相关代码：
- `phase5/kernel.c`：`handle_exception`（sync→EC 0x15 走 syscall，其余打印后死循环）、`raw_syscall`、`init_user`。
- `phase5/proc.c`：`thread_create_user`、`sys_fork`、`sys_exec`（`(void)name` 忽略参数）、`sys_wait`、`schedule`。
- `phase5/syscall.c`：`handle_syscall` 用 `switch` 分发，直接解引用用户指针（如 write 的 `buf[i]`）。
- `phase5/vectors.S`：SAVE_EL0/EL1、RESTORE_EL0/EL1；`ret_from_fork`。
- `phase5/mm.c`：`create_user_pgdir`、`map_page`、页分配器；页表 AP 位 `1UL<<6`=EL0 RW。
- `phase5/Makefile`：全局 `-mgeneral-regs-only`（用户程序与内核同源编译，故禁 FP）。
- 系统调用号已按 Linux ABI（write=64/exit=93/getpid=172/fork=220/exec=221/wait=260）。

## Goals / Non-Goals

**Goals:**
- 用户 fault 杀进程不崩内核；初始栈 ABI 正确；exec 传 argv/envp；EL0 能算浮点；堆能扩展；syscall 参数安全拷贝；syscall 表分发 + 负 errno。
- 建立后续 P7(libc)/P8(VFS)/P9(信号)/P10(COW) 都依赖的公共机制。

**Non-Goals:**
- 不做 libc（P7）；不做 VFS/文件（P8）；不做信号（P9）；不做 COW/demand paging 的服务性缺页（P10，本 phase 缺页只"杀"）。
- 不做内核高半布局重构、不做 swap、不做 mmap。
- 不引入每进程 VMA 结构（P6 只需 brk/栈两个区域的最小记录；完整 VMA 抽象留待 P10+）。

## Decisions

### D1: 用户 fault 处理策略 —— 缺页路径统一入口，先"杀"后"服务"
在 `handle_exception` 中按 `(ESR.EC, SPSR_EL1.M[3:2])` 区分四象限：EL0-sync/EL0-irq/EL1-sync/EL1-irq。用户同步 abort（EC 0x20/0x21/0x24/0x25 且 M==0）→ 打印 PID/PC/FAR/EC → 走"杀进程"（复用 `thread_exit` 式回收：状态置 ZOMBIE、回收 kstack/pg_dir、`schedule()`）。这是未来 COW/demand paging 的同一入口（届时在此加"能否解决"分支）。
- **替代**：每个 fault 分支单独处理。弃：耦合、难扩展。

### D2: 初始用户栈用独立构造器
新增 `build_user_stack(pg_dir, argv, envp) -> sp`：把 argc/argv/NULL/envp/NULL/auxv(AT_NULL) 按 AAPCS64 布局写入用户栈页（页从 0x410000 高地址向下，sp 16B 对齐），字符串本身也拷入栈区。`sys_execve` 与 `thread_create_user` 都调用它。
- **替代**：手工内联在 exec 里。弃：fork/exec 两处都要用，且 P8 还要复用。

### D3: 用户指针经 copy_from_user/copy_to_user
`copy_from_user(dst, usrc, len)` 先按当前进程页表做**范围验证**（start/end 逐页查 L3 PTE 是否映射且 EL0 可访问），不通过返回 `-EFAULT`。write/execve 的参数与 buffer 一律改走它。内核态永不解引用裸用户指针。
- **替代**：fault-fixup（异常表重定位）。弃：教学复杂且需要为每条访存建 fixup；范围验证对本项目页表模型足够。

### D4: exec 签名改为 execve 语义
`sys_exec` → `sys_execve(const char *path, const char **argv, const char **envp)`，argv/envp 从用户空间经 copy 逐项入核，构造初始栈。现有"嵌入 C 数组的扁平/ELF 程序"仍作为唯一路径源（P8 才接 VFS）。
- **替代**：保持 `(void)name`。弃：不满足"跑真程序"的传参需求。

### D5: FPU 用 eager 保存，内核保持无 FP
`CPACR_EL1` 设 `FPEN=11`（bit20/21）放行 EL0/EL1。新增 `struct fp_context { unsigned long q[32][2]; unsigned long fpcr, fpsr; }` 挂到 task，上下文切换时保存/恢复。内核编译仍带 `-mgeneral-regs-only`（内核永不碰 FP → 无需在内核上下文存 FP）；仅用户程序编译放开该选项。
- **替代**：lazy FP（首用 trap + 惰性存）。弃：需要额外的"首次使用"陷阱分发；eager 对 4KB/线程可接受，教学清晰。文档中讲解 lazy 作为进阶。

### D6: brk 以"区域记录"管理
task 增加 `unsigned long brk_start; unsigned long brk;`。`SYS_BRK(addr)`：addr==0 返回当前 brk；增长时按页 `map_page`（EL0 RW），收缩时 `free_page`+清 PTE，返回新 brk。不建 VMA 链表（P6 最小）。
- **替代**：完整 VMA。弃：P6 只有代码/栈/堆三区，VMA 是过度设计。

### D7: sys_call_table + 负 errno
`handle_syscall` 从 `switch` 改为查 `static const syscall_fn sys_call_table[]`（越界→`-ENOSYS`），返回值一律负 errno（成功 `>=0`）。用户侧约定（P7 libc 处理）`ret<0 → errno=-ret, return -1`。
- **替代**：保留 switch。弃：P7 之后系统调用会快速增长，表更可维护且是教学点。

## Risks / Trade-offs

- **[FP 现场 4KB/线程 内存开销]** → 每线程一页，可接受；文档中说明与 lazy 方案的取舍。
- **[范围验证 copy_from_user 与 P10 页表/缺页演进耦合]** → P6 验证逻辑集中在 `copy_from_user` 内部一个函数，P10 引入 COW 页时更新该函数即可。
- **[execve 仍只认嵌入程序，path 参数暂为占位]** → P6 文档明确 path 语义延后到 P8（VFS）；接口先立住。
- **[杀进程路径与 thread_exit 重复]** → 复用同一回收辅助函数，避免两套逻辑漂移。
- **[初始栈空间有限（单页 0x410000）]** → 单页 4KB 放 argv/envp 足够教学场景；P8 起可扩展为多页。

## Migration Plan

在 phase5 目录基础上增量修改（拷贝 phase5 为 phase6 再改），保持每阶段独立可 `make && qemu`。演示程序经 `user_elf` C 数组嵌入（沿用现有 regen-user 流程）。

## Open Questions

- 无（所有设计决策均已在本 change 内定案）。
