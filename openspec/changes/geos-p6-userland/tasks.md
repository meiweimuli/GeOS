## 1. 地基：phase6 目录与用户 fault 隔离

- [x] 1.1 从 phase5 拷贝为 phase6（boot/vectors/sched/uart/kprintf/dtb/mm/heap/gic/timer/irq/proc/syscall/elf/user_elf/kernel + Makefile），验证：`make` 通过且 QEMU 输出与 phase5 一致。
- [x] 1.2 在 `kernel.c handle_exception` 中按 (EC, SPSR_EL1.M[3:2]) 区分用户/内核 fault；用户同步 abort（EC 0x20/0x21/0x24/0x25 且 M==0）走杀进程路径（打印 PID/PC/FAR/EC → 回收 kstack/pg_dir → schedule()），内核 fault 保持打印+停机；验证：crash 演示程序触发后内核继续运行其他任务。
- [x] 1.3 把杀进程回收逻辑收敛为共享辅助函数（供 fault 与 thread_exit 复用），验证：两者行为一致无重复代码。

## 2. 初始用户栈 ABI 与 exec 传参

- [x] 2.1 实现 `build_user_stack(pg_dir, argv, envp)`：argc/argv/NULL/envp/NULL/auxv(AT_NULL) 按 AAPCS64 布局写入用户栈页（0x410000 向下），字符串拷入，sp 16B 对齐返回；验证：用户 `_start` 能读到 argc=2、argv 正确。
- [x] 2.2 新增 `copy_from_user/copy_to_user`（逐页按当前进程 L3 PTE 验证映射与 EL0 权限，失败返回 -EFAULT）；验证：坏指针调用返回 -EFAULT 且内核不死机。
- [x] 2.3 `sys_exec` → `sys_execve(path, argv, envp)`：argv/envp 经 copy 逐项入核，调 `build_user_stack` 重设 regs->pc/sp；验证：exec 后的程序打印出自己的 argv。
- [x] 2.4 `thread_create_user` 改为同样用 `build_user_stack` 构造初始现场；验证：init_user 启动即带 argc/argv。

## 3. FPU

- [x] 3.1 `mmu_init`/启动路径配置 `CPACR_EL1`（FPEN=11）放行 EL0/EL1；验证：用户浮点指令不再触发 Unknown EC。
- [x] 3.2 定义 `struct fp_context`（q0-q31 + fpcr + fpsr，4KB/线程），挂到 task，上下文切换保存/恢复；验证：多用户任务轮转后浮点结果不串。
- [x] 3.3 内核编译保持 `-mgeneral-regs-only`，用户程序编译放开；验证：内核构建无误，用户程序可用浮点。

## 4. brk 堆

- [x] 4.1 task 增加 `brk_start`/`brk`（fork 时继承），新增 `SYS_BRK`（增长按页 map_page EL0 RW、收缩 free_page+清 PTE）；验证：用户循环 brk 分配无越界。
- [x] 4.2 `sys_fork`/`sys_execve` 正确维护子进程 brk 区域；验证：fork/exec 后堆区域独立正确。

## 5. 分发与约定

- [x] 5.1 `handle_syscall` 改查 `sys_call_table`（越界 → -ENOSYS），write/exit/getpid/fork/execve/wait/brk 全部入表；验证：越界 syscall 号返回 -ENOSYS。
- [x] 5.2 系统调用返回值统一为负 errno 约定（失败负值、成功非负），write/execve 参数改走 copy_from_user；验证：坏指针 write 返回 -EFAULT。
- [x] 5.3 逐项核对所有现存 syscall 不直接解引用用户指针；验证：代码评审无裸解引用。

## 6. 演示程序与文档

- [x] 6.1 新增 `user/hello-args.c`（打印 argc/argv）、`user/crash.c`（故意 NULL 解引用）、`user/float.c`（浮点），沿用 user_elf 嵌入流程；验证：三个演示程序在 QEMU 全跑通。
- [x] 6.2 撰写 `phase6.md`：差异表 + 每个新增/修改代码块的逐行中文讲解 + Windows/macOS 运行命令 + 真实 QEMU 输出。**硬指标验收（对照 AGENTS.md，全部满足才可勾选）**：① 用 `diff -rq phase5/ phase6/`（排除 kernel.bin 与构建产物）列出本 phase 新增/修改文件清单；② 统计 phase6.md 中讲解代码块数（` ```c `/` ```.S ` 围栏数）≥ 清单文件数；③ 清单中每个文件在 phase6.md 都有对应讲解代码块（逐一对照）；④ 每个讲解为中文逐行注释，解释"做什么/为什么"，非复述代码；⑤ `make && qemu` 实测输出与文档记录一致。
- [x] 6.3 更新 `KNOWLEDGE.md`（通用知识定位：写机制原理，不写 GeOS 实现细节——实现讲解归 phase6.md）：在第 5 章补充"用户态地基"词条（EL0 运行与 EL1 内核切换、进程地址空间布局、用户栈 ABI 初始布局、系统调用 ABI（参数寄存器/负 errno 约定）、FPU 状态与 CPACR、brk 堆约定、copy_from_user 地址校验原则），标注 `file:line` 回查源码；登记进第 9 章阅读路线表；验证：词条为原理层通用知识，file:line 回查成立。
