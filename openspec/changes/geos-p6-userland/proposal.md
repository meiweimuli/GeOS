## Why

Phase 5 交付了 fork/exec/wait，但用户程序仍以手写汇编嵌入内核、无启动参数、一崩溃就整机死循环。新的北向标是"**跑真程序**"（用 `aarch64-elf-gcc` 编译的 freestanding C 程序在 GeOS 上运行）——它必须能带正确启动现场执行、能崩而不拖垮内核、能扩展堆、能算浮点。这些是用户态一切后续（libc、VFS、信号、COW）的公共地基，全部在本 change 落地。

## What Changes

- 用户异常缺页路径：区分 EL0/EL1 fault，用户 fault → 打印现场并杀进程（替换 `kernel.c` 的 `while(1){}`）。
- 按 AAPCS64 构造初始用户栈（`argc/argv/envp/auxv`），`exec` 从忽略参数改为 `execve(path, argv, envp)` 真实传参。
- 开启 EL0 FPU（`CPACR_EL1`），上下文切换保存/恢复 FP 现场；内核保持 `-mgeneral-regs-only`，用户程序放开。
- `brk` 系统调用：每进程堆区按需扩展/收缩（`mm.brk`/`mm.brk_start`）。
- `copy_from_user`/`copy_to_user`（坏指针 → `-EFAULT`），系统调用参数全部安全拷贝。
- 系统调用分发从 `switch` 重构为 `sys_call_table`，越界号返回 `-ENOSYS`。
- errno 约定：内核返回负 errno（Linux 风格）。
- 演示程序：`hello-args.c`（打印 argc/argv）、`crash.c`（故意 NULL 解引用）、`float.c`（浮点）。

## Capabilities

### New Capabilities
<!-- None — 本 change 全部需求都是既有 geos-kernel 能力的增量。 -->

### Modified Capabilities
- `geos-kernel`: 在 Phase 0–5 需求之上新增 Phase 6（用户态地基）需求：用户异常缺页处理、初始用户栈 ABI、execve 传参、FPU 现场、brk 堆、安全参数拷贝与 syscall 表分发。delta spec 追加到 `openspec/specs/geos-kernel/spec.md`。

## Impact

- **代码**（phase5 基础上增量）：
  - `kernel.c`：`handle_exception` 增加用户 fault 杀进程分支；`raw_syscall` 保持。
  - `proc.c`：`sys_exec` → `sys_execve(path, argv, envp)`；`thread_create_user`/`sys_fork` 补 FP 现场；task 增加 `mm.brk`。
  - `syscall.c`：`handle_syscall` 改查 `sys_call_table`；新增 `SYS_BRK`。
  - `mm.c`：`CPACR_EL1` 配置、FP 上下文结构（`struct fp_context`）。
  - 新增 `user/` 演示程序（hello-args/crash/float），沿用 `user_elf` C 数组嵌入。
- **约定**：errno 语义（内核负值返回）；系统调用参数一律经 `copy_from_user`。
- **约束延续**：所有新代码必须附逐行中文讲解文档（Phase 6 文档）。
