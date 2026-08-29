## Why

Phase 6 让用户 fault 直接杀进程，但进程没有"被通知/自行处理"的能力——真实程序依赖信号（SIGSEGV 崩溃前清理、SIGINT 响应、进程间通知 `kill`）。信号是"异常与进程模型交汇"的最难一课：内核要在用户栈上构造调用帧、让 handler 在进程上下文运行、再完整恢复原现场。这一 phase 交付最小信号机制，并与 P6 的用户 fault 路径联动（SIGSEGV 默认动作=杀进程）。

## What Changes

- 信号基础设施：task 增加 `pending`/`mask` 位图 + 每信号 handler 表（SIGSEGV/SIGILL/SIGFPE/SIGINT/SIGKILL/SIGTERM…）。
- 系统调用：`kill(pid, sig)`、`signal(sig, handler)`（sigaction 简版）、`sigreturn`。
- 派发时机：返回用户态前（syscall 返回 / 调度切入）检查 pending，未屏蔽则派发；SIGKILL/SIGSTOP 不可捕获、不可屏蔽。
- **sigreturn + trampoline**：在用户栈构造信号帧 → `eret` 进 handler → handler 调 `sigreturn` → 内核恢复原寄存器现场再 `eret` 回被中断点。
- 默认动作：SIGSEGV/SIGILL/SIGFPE → 终止进程（复用 P6 杀进程路径，打印 `signal N`）；SIGINT 等可自定义。
- 信号屏蔽字：`mask` 继承/设置，handler 执行期间自动屏蔽自身。
- 演示：handler 捕获 SIGSEGV 打印并继续、kill 跨进程通知、屏蔽演示。

## Capabilities

### New Capabilities
- `geos-signals`: 内核信号能力——信号基础设施（pending/mask/handler 表）、`kill`/`signal`/`sigreturn` 系统调用、用户 handler 的 trampoline 派发与恢复、默认动作与可捕获性规则。这是"进程被中断事件通知并响应"的能力。

### Modified Capabilities
- `geos-kernel`: 在既有需求上新增 Phase 9（信号集成）需求——用户 fault 与信号默认动作联动、返回用户态前派发挂起信号。delta spec 追加到 `openspec/specs/geos-kernel/spec.md`。

## Impact

- **代码**（基于 phase8）：
  - 新增 `signal.h/c`：pending/mask/handler 表、`signal_deliver`（trampoline 帧构造）、默认动作。
  - `proc.c`：`thread_exit`/杀进程路径接 `signal N` 语义；task 增加信号字段。
  - `syscall.c`：`sys_call_table` 增加 `SYS_KILL`、`SYS_SIGNAL`、`SYS_SIGRETURN`。
  - `kernel.c handle_exception`：用户 fault 改为先查信号默认动作（SIGSEGV）再终止。
  - `vectors.S`/`ret_from_syscall`：返回用户态前插入信号检查点。
  - `user/`：signal 演示程序（handler 捕获、kill、屏蔽）。
- **约定**：信号号与默认动作遵循 POSIX 语义子集；handler 现场经 `sigreturn` 恢复。
- **约束延续**：所有新代码附逐行中文讲解文档（Phase 9 文档）。
