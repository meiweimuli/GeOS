## 1. 锁与原子

- [x] 1.1 新增 `spinlock.h/c`：`ldxr/stxr` 实现 spin_lock/spin_unlock + 原子自增；验证：单核下锁不破坏现有行为。
- [x] 1.2 共享结构上锁：页分配器 free_list、堆、kprintf(UART)、zombie_stacks、tasks[] 访问；验证：加锁后单核行为不变，代码评审确认无裸共享访问。

## 2. 多核启动

- [x] 2.1 解析 DTB 的 cpu-release-addr（spin-table mailbox），主核把次核跳转地址写入并 dsb；验证：QEMU 双核启动，次核打印 mpidr。
- [x] 2.2 `secondary_entry`：每核设栈（per-cpu 数组）、装 VBAR_EL1、daifset 屏蔽中断、就绪后 daifclr 进调度循环；验证：次核稳定进入 idle，无中断风暴。
- [x] 2.3 per-cpu 变量：`current`/`cpu_id` 改按核索引；验证：各核 `current` 独立、日志显示核号。

## 3. per-cpu 调度

- [x] 3.1 `struct rq` 每核一份（队列+锁），`schedule()` 从本核 rq 取任务；验证：任务分布到多核运行。
- [x] 3.2 `wake_task` 跨核时发 SGI_RESCHEDULE；`irq.c` 分派 SGI：重调度标志/唤醒；验证：A 核唤醒 B 核上的任务立即生效。

## 4. 负载均衡与验证

- [x] 4.1 空核 `steal_task` 从其他核 rq 偷一个任务；验证：双核一个 rq 空、另一个有任务时，任务被偷走运行。
- [x] 4.2 共享计数器演示：多核并发自增（加锁），结果=期望总数；无锁版本展示丢更新（对比教学）；验证：加锁版本计数正确。
- [x] 4.3 全阶段回归：phase11 下此前所有演示（进程/syscall/信号/COW）在多核上仍正确；验证：QEMU 双核回归通过。

## 5. 文档

- [x] 5.1 撰写 `phase11.md`：差异表 + 锁/原子/多核启动/per-cpu rq/SGI/负载均衡/屏障每代码块逐行中文讲解 + Windows/macOS 运行命令（含 `-smp 2`）+ 真实 QEMU 输出。**硬指标验收（对照 AGENTS.md，全部满足才可勾选）**：① 用 `diff -rq phase10/ phase11/`（排除 kernel.bin 与构建产物）列出本 phase 新增/修改文件清单；② 统计 phase11.md 中讲解代码块数（` ```c `/` ```.S ` 围栏数）≥ 清单文件数；③ 清单中每个文件在 phase11.md 都有对应讲解代码块（逐一对照）；④ 每个讲解为中文逐行注释，解释"做什么/为什么"，非复述代码；⑤ `make && qemu` 实测输出与文档记录一致。
- [x] 5.2 更新 `KNOWLEDGE.md`（通用知识定位：写机制原理，不写 GeOS 实现细节——实现讲解归 phase11.md）：新增"多核（SMP）"词条（ldxr/stxr 原子与自旋锁原理、多核启动方式（spin-table/PSCI）、per-cpu 数据、SGI/IPI、负载均衡、内存屏障——原理层），标注 `file:line` 回查源码；登记进第 9 章阅读路线表；验证：词条为原理层通用知识，file:line 回查成立。
