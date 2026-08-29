## Context

GeOS 已完成 Phase 0–8。P6 建立了用户 fault 路径（杀进程），P7 用户侧 libc，P8 VFS/initramfs。信号是"异常与进程模型交汇"的最难一课：本 change 实现最小信号机制，并让 P6 的用户 fault 路径与信号默认动作联动（SIGSEGV 终止 = 带信号语义的杀进程）。

相关既有物：
- P6 `kernel.c handle_exception`：用户同步 abort → 杀进程路径（打印 PID/PC/FAR/EC → 回收 → schedule()）。
- P6 `proc.c`：task_struct、`thread_exit`、`sys_fork`/`sys_execve`（复制 trapframe 与现场）。
- P6 `vectors.S`：SAVE_EL0/RESTORE_EL0、`ret_from_fork`；`common_sync_el0` → `handle_syscall` → `RESTORE_EL0`。
- P6 sys_call_table + 负 errno；P8 VFS 后 syscall 面已完整。
- P7 用户侧 libc（`user/`），演示程序嵌入/initramfs 均可。

## Goals / Non-Goals

**Goals:**
- pending/mask/handler 表；`kill`/`signal`/`sigreturn` 三个 syscall。
- 返回用户态前派发未屏蔽信号；handler 在进程上下文运行；`sigreturn` 恢复现场。
- 默认动作（SIGSEGV/SIGILL/SIGFPE/SIGINT/SIGTERM→终止；SIGKILL/SIGSTOP 不可捕获不可屏蔽）。
- P6 用户 fault 路径改为经信号机制（有 handler 则派发，无则终止）。

**Non-Goals:**
- 不做信号队列（每信号只保留一个 pending 位，POSIX 排队语义略）。
- 不做实时信号/`sigprocmask` 完整面（可用 `signal` 带 mask 参数简代，或加最小 `sigprocmask`）。
- 不做嵌套信号（handler 执行中不派发另一信号，除非实现简单重入——本 phase 自动屏蔽当前信号即可）。
- 不做进程组/会话/tty 的 job control。

## Decisions

### D1: 派发点收敛到"返回用户态前"
在 `handle_syscall` 返回后、`RESTORE_EL0` 之前插入 `signal_deliver()` 检查点；调度切入用户任务时（`ret_from_fork`/`ret_from_schedule`）也检查。
- **替代**：仅在 syscall 返回时检查。弃：中断/调度切入也可能有挂起信号；两处检查点覆盖主要路径。
- **实现**：`signal_deliver` 检查 `pending & ~mask`，非空且非 SIGKILL 则构造信号帧。

### D2: 用户栈信号帧 + trampoline（核心决策）
handler 需要"进得去、回得来"。在用户栈压入一个 `sigframe`（保存的寄存器现场 + 信号号），设置 `pc=handler`、`sp=信号帧上方`，`eret` 进 EL0 执行 handler。handler 末尾调用 `sigreturn`，内核用帧里保存的现场恢复寄存器并 `eret` 回被中断点。
- **替代 A**：内核直接跳 handler 不回。弃：无法恢复现场。
- **替代 B**：用内核栈存现场、`eret` 进 handler 后靠 `sigreturn` 从内核栈恢复。弃：handler 运行期间现场必须属于该进程且可恢复——放用户栈最直观，也是 Linux `rt_sigframe` 的真实做法。
- 帧布局：`struct sigframe { struct pt_regs regs; int signum; }`，置于 `sp - sizeof(sigframe)`，`sp` 16B 对齐。

### D3: 可捕获性与默认动作规则集中一张表
`struct sigaction { unsigned long handler; unsigned long mask; }` 数组；`SIGKILL/SIGSTOP` 强制默认（不可捕获、不可屏蔽）。默认动作表：terminate 集合 vs ignore 集合。
- **替代**：散落 if。弃：表驱动是教学点，且 P10+ 扩展信号集时只需改表。

### D4: fault 路径统一走信号
`handle_exception` 用户 abort 分支：查该信号的 handler，有则置 pending 并派发（交 D2），无则走终止（打印 `signal N` + 复用杀进程路径）。
- **替代**：fault 仍直接杀，信号只服务 kill()。弃：SIGSEGV 语义正是"fault 触发信号"，两者必须打通（spec 已要求）。

### D5: mask 语义最小实现
`mask` 位图随 fork 继承；`signal()` 安装 handler 时允许附 mask；handler 派发时自动在 mask 中置位本信号，`sigreturn` 时恢复调用前 mask。
- **替代**：完整 `sigprocmask`。弃：教学最小；自动屏蔽自身已满足 spec 的 Masking 需求。

## Risks / Trade-offs

- **[trampoline 栈帧破坏用户栈]** → sigframe 从当前用户 sp 向下压，恢复时回弹；若用户栈接近页底需检测（本 phase 演示程序栈充足，文档说明溢出风险）。
- **[信号在 syscall 中途到达的时机]** → 只在前台（返回用户态前）派发，不做异步中断内派发；文档说明与 Linux 的差异。
- **[handler 里再做 syscall（重入）]** → `signal_deliver` 置位当前信号 mask，避免同信号递归；其他信号可再派发（简单嵌套允许）。
- **[SIGKILL 派发即时性]** → SIGKILL 不构造帧直接终止；文档强调其不可屏蔽不可捕获。

## Migration Plan

在 phase8 目录基础上拷贝为 phase9。先加信号基础设施与三个 syscall，再接派发点与 fault 联动，最后演示程序验证。

## Open Questions

- 无（派发点、帧布局、fault 联动、mask 语义均在决策中定案）。
