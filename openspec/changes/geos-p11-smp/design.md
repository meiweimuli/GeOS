## Context

GeOS 目前单核：`boot.S` 让非 0 核 `wfe` 死等；调度/堆/打印无锁（关中断即原子）。本 change 交付多核能力：自旋锁 → 唤醒核 → per-cpu rq → SGI → 负载均衡。这是规划中明确"必须先有锁"的一步（旧 geos-kernel-build 的 7.3 曾缺此前置）。

相关既有物：
- `boot.S`：`mpidr_el1` 判核、非 0 核 `wfe` 停车（`boot.S:14-19`）。
- `phase5/proc.c`：全局 `tasks[]`、`current` 全局变量、`schedule()` 轮转、`zombie_stacks`。
- `phase2/gic.c`：GICv2，PPI27 定时器已配；SGI 0-15 未用。
- `phase5/mm.c`：全局 `free_list`；`kprintf.c`：共享 UART。
- DTB：QEMU virt 默认 spin-table（secondary cores 在 DTB 的 cpu 节点寄存器处轮询 mailbox）。

## Goals / Non-Goals

**Goals:**
- `ldxr/stxr` 自旋锁 + 原子；保护调度/堆/页/打印等共享结构。
- spin-table 唤醒次核：每核栈、向量表、调度循环。
- per-cpu rq 与 per-cpu current；SGI 重调度与唤醒；简单负载均衡（空核偷任务）。
- 屏障语义在锁/原子里落实。

**Non-Goals:**
- 不做 NUMA/调度类/优先级（仍轮转）。
- 不做迁移均衡的精细策略（只"空核偷一个"）。
- 不做 per-cpu 缓存/percpu 的完整机制（最小 per-cpu 变量即可）。
- 不做死锁检测/锁调试框架。

## Decisions

### D1: 自旋锁用 ldxr/stxr，带关中断分层
`spin_lock`（`ldxr w0,[x]`; `cbnz` 重试; `stxr` 判成功）+ `spin_unlock`。锁内若可能被中断打断的临界区，用 `irq_disable`+锁 的分层（记录旧 DAIF，解锁恢复）防死锁。
- **替代**：仅关中断。弃：多核下关中断只关本核，无法互斥他核。
- **替代**：带中断保存的 spin_lock_irqsave。弃：教学上先分立"纯锁"与"锁+关中断"两层，文档讲清差异。

### D2: per-cpu 用"CPU 号索引数组"而非 TPIDR 基址
`unsigned long __percpu[NCPU][...]` 风格：`current`/`rq`/`cpu_id` 用 `cpu = mpidr & 3` 索引。次核启动时 `TPIDR_EL1` 存核号（可选），但数据结构用数组。
- **替代**：TPIDR_EL1 基址 + 偏移。弃：数组实现直观，教学清楚；TPIDR 作为进阶提及。

### D3: 次核启动走 DTB spin-table
QEMU virt 的 DTB 在 `/cpus/cpu@N` 的 `cpu-release-addr` 给出 mailbox 物理地址。主核把 `release_addr` 写入"次核跳转地址（每核各自的 secondary_entry 包装）"并 `dsb`；次核轮询该地址非 0 后跳转。`secondary_entry` 给次核设栈/向量表/`daifclr`/进入调度循环。
- **替代**：PSCI 调用（`hvc`）。弃：spin-table 是 QEMU virt 默认且简单直接；PSCI 留作文档提及。

### D4: 调度器改 per-cpu rq + 锁
`struct rq { struct task **queue; int len; spinlock_t lock; }` 每核一份。`schedule()` 从本核 rq 取任务；`wake_task(t)` 时若目标核 rq 需重调度则发 SGI（`IPI_RESCHEDULE`）；空核偷任务（`steal_task`）。`zombie_stacks`/`tasks[]` 数组访问全上锁。
- **替代**：共享单 rq + 全局锁。弃：违背 per-cpu 教学点且会成锁热点。

### D5: SGI 用两个预留号
GIC SGI：`IPI_RESCHEDULE`（通知他核重跑调度）、`IPI_WAKE`（唤醒 wfe 空核）。`irq.c` 里按 `iar & 0xF` 分派；接收端 `irq_disable` 后安全重调度或置标志。
- **替代**：只用 timer 中断做一切。弃：跨核及时性需要主动 SGI。

### D6: 全局共享结构逐一上锁
页分配器 `free_list`、堆、`kprintf`（UART）、`zombie_stacks`、`tasks[]` 访问都加锁；锁顺序约定（先 rq 锁再 allocator 锁之类）写入文档防死锁。
- **替代**：仅调度器上锁。弃：页/堆/打印并发出错（同核不同核）都会静默损坏。

## Risks / Trade-offs

- **[死锁（锁顺序/关中断+锁）]** → 定义全局锁顺序 + 临界区尽量短；文档给死锁案例。
- **[次核向量表/栈未就绪就收到中断]** → 次核入口先装 `VBAR_EL1`、设 `sp`、`daifset` 屏蔽中断，全部就绪后才 `daifclr`。
- **[SGI 丢失/重入]** → SGI 置 pending 标志，接收端循环处理；与 timer 同入 IRQ 路径天然串行。
- **[负载均衡只在空核触发]** → 简单策略符合 Non-Goal；文档说明与真实调度器（周期迁移）差距。
- **[spin-table mailbox 在 DTB 内被页分配覆盖]** → 复用 P1 的 `dtb_relocate` 保护；主核在 `mm_init` 前就解析 mailbox 地址。

## Migration Plan

在 phase10 目录基础上拷贝为 phase11。顺序：锁/原子 → 共享结构上锁 → spin-table 唤醒次核 → per-cpu rq → SGI → 负载均衡。每步可 `make && qemu`（双核验证）。

## Open Questions

- 无（锁方案、启动路径、per-cpu 形态、SGI 号均在决策中定案）。
