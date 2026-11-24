## 1. 信号基础设施

- [x] 1.1 新增 `signal.h/c`：`struct sigaction{handler,mask}` 表（SIGSEGV/SIGILL/SIGFPE/SIGINT/SIGTERM/SIGKILL/SIGSTOP）+ task 增加 `pending`/`mask` 位图 + 默认动作表（terminate/ignore）；验证：`proc_init`/`sys_fork` 后各进程信号状态初始化正确。

## 2. 信号系统调用

- [x] 2.1 `sys_kill(pid, sig)`：置目标进程 pending 位，目标不存在 → -ESRCH；验证：kill 后目标 pending 含该信号。
- [x] 2.2 `sys_signal(sig, handler)`：安装/清除 handler，SIGKILL/SIGSTOP 拒绝（-EINVAL）；验证：不可捕获信号设置 handler 返回 -EINVAL。
- [x] 2.3 三个 syscall（kill/signal/sigreturn）加入 `sys_call_table`，`mini.h` 同步；验证：越界/非法参数返回负 errno 且内核不死。

## 3. 派发与恢复（核心）

- [x] 3.1 `signal_deliver`：检查 `pending & ~mask`，非空则构造用户栈 `sigframe`（`struct pt_regs` + signum，sp 16B 对齐），设 `pc=handler`、`sp=帧上方`，`eret` 进 EL0；SIGKILL 不构造帧直接终止；验证：handler 被调用且收到正确 signum。
- [x] 3.2 派发点：`handle_syscall` 返回后（`RESTORE_EL0` 前）与调度切入用户任务时调用 `signal_deliver`；验证：kill 后进程返回用户态时 handler 运行。
- [x] 3.3 `sys_sigreturn`：从 `sigframe` 恢复寄存器现场（含 mask），`eret` 回被中断点；验证：handler 完成后执行从原处继续，现场无损坏。

## 4. fault 与信号联动

- [x] 4.1 `handle_exception` 用户 abort 分支改为经信号机制：有 handler → 置 pending 派发；无 → 打印 `signal N` 并终止（复用 P6 杀进程路径）；验证：带 SIGSEGV handler 的程序崩后继续运行，不带 handler 的崩后其他任务不受影响。

## 5. 演示程序与文档

- [x] 5.1 演示：handler-sigsegv.c（捕获 SIGSEGV 打印并继续）、kill-demo.c（父子 kill 通知）、mask-demo.c（屏蔽-解除-递达）；验证：QEMU 全跑通。
- [x] 5.2 撰写 `phase9.md`：差异表 + 信号机制每代码块逐行中文讲解（重点：trampoline/帧布局/sigreturn）+ Windows/macOS 运行命令 + 真实 QEMU 输出。**硬指标验收（对照 AGENTS.md，全部满足才可勾选）**：① 用 `diff -rq phase8/ phase9/`（排除 kernel.bin 与构建产物）列出本 phase 新增/修改文件清单；② 统计 phase9.md 中讲解代码块数（` ```c `/` ```.S ` 围栏数）≥ 清单文件数；③ 清单中每个文件在 phase9.md 都有对应讲解代码块（逐一对照）；④ 每个讲解为中文逐行注释，解释"做什么/为什么"，非复述代码；⑤ `make && qemu` 实测输出与文档记录一致。
- [x] 5.3 更新 `KNOWLEDGE.md`（通用知识定位：写机制原理，不写 GeOS 实现细节——实现讲解归 phase9.md）：在第 5 章补充"信号机制"词条（信号模型：pending/mask/handler、递达点与异步语义、信号帧与 trampoline 原理、默认动作与可捕获性、fault 与信号关系——原理层），标注 `file:line` 回查源码；登记进第 9 章阅读路线表；验证：词条为原理层通用知识，file:line 回查成立。
