## Why

GeOS 目前只有 0 号核在跑，其余核在 `boot.S` 里 `wfe` 停车（`mpidr_el1` 判断 + `wfe` 死等）。单核下"关中断"就是同步；多核下还需要真正的锁与核间通信。真实内核必须多核并行。本 change 唤醒次要核心、引入自旋锁、per-cpu 就绪队列、SGI/IPI 核间中断与简单负载均衡，让调度器跨核运行——并让此前"关中断即原子"的单核假设得到修正。

## What Changes

- 自旋锁 + 原子操作：`ldxr/stxr` 实现 `spin_lock`/`spin_unlock`/原子自增，覆盖共享结构（调度器、就绪队列、页分配器、kprintf）。
- 唤醒次要核心：按 DTB 的 spin-table（QEMU virt 默认）给每核分配内核栈、装向量表、进入调度循环。
- per-cpu 数据与 per-cpu 就绪队列：每核自己的 `rq` 与定时器；`current` 改为 per-cpu。
- SGI/IPI：GIC SGI（0-15）用于踢醒空闲核、跨核重调度。
- 简单负载均衡：核的 rq 为空时从其他核偷任务。
- 内存屏障教学落地：锁/原子里 `ldxr/stxr` 的互斥语义与 `dmb/isb` 的配合。
- 演示：多核跑线程、各核打印 mpidr、共享计数器经锁自增一致。

## Capabilities

### New Capabilities
- `geos-smp`: 内核多核能力——自旋锁与原子操作、多核启动（spin-table）、per-cpu 数据/就绪队列、SGI/IPI 核间通信与重调度、简单负载均衡。这是并发与并行运行的能力。

### Modified Capabilities
- `geos-kernel`: 在既有需求上新增 Phase 11（SMP 集成）需求——调度与同步从单核关中断改为多核锁保护。delta spec 追加到 `openspec/specs/geos-kernel/spec.md`。

## Impact

- **代码**（基于 phase10）：
  - 新增 `spinlock.h/c`（ldxr/stxr、原子）、`percpu.h`（per-cpu 变量）、`smp.c`（spin-table 唤醒、核号）。
  - `boot.S`：次要核不再死等，改为按 spin-table mailbox 跳转；保留 0 号核路径。
  - `proc.c`：`schedule`/就绪队列改 per-cpu + 锁保护；`current` per-cpu。
  - `irq.c`：SGI 处理（接收端重调度/唤醒）。
  - `mm.c`/`kprintf.c`/`heap.c`：共享结构加锁。
  - `gic.c`：SGI 配置与发送。
- **约定**：任何跨核共享数据必须持锁访问；中断处理内加锁用"关中断+锁"分层（防死锁）。
- **约束延续**：所有新代码附逐行中文讲解文档（Phase 11 文档）。
