## Context

本 change 是"向真实内核继续前进"的可选项目录（见 proposal.md），不实现任何功能。此设计文档为每个可选项给出**粗粒度方向**，供将来选定某项时作为起点展开成独立 change 的 design。所有选项均假定继续沿用 GeOS 现有教学约定（逐行中文讲解、一 change 一 phase、QEMU virt 平台）。

## 选项设计要点（每个均可独立细化）

### A1 设备模型（DT 驱动匹配）
- 把 pl011/GIC/timer 改造为 `struct driver { name, compatible, probe }` + `struct device` + 总线（platform 总线雏形）。
- 启动时遍历 DTB `/compatible`，`probe` 匹配。
- 教学点：Linux `bus/driver/device` 模型、"设备树驱动硬件"。

### A2 virtio-blk 块设备
- 新增 `virtio-mmio` 传输 + `virtio-blk` 设备驱动：MMIO 配置/队列寄存器 + 中断 + virtqueue（描述符环）。
- 教学点：DMA 映射、描述符环、真实设备协议；为后续真 FS（ext2-lite）铺路。

### A3 framebuffer 图形输出
- 读 DTB `/chosen` 的 framebuffer 地址/尺寸/stride，直接向显存写像素；内置 8x8 点阵字库渲染文本。
- 教学点：ARM 无 VGA 文本模式、显存直写。

### B1 mmap/munmap + VMA
- `struct vm_area { vaddr, len, flags, offset, ... }` 链表替换 P10 的 pending/区域记录。
- `mmap`（匿名 + 文件映射）与 `munmap`；缺页服务据此分配/换入。
- 教学点：地址空间即区域列表；`mmap` 与 fault 联动（P10 缺页引擎复用）。

### B2 内核高半布局
- linker 基址改高地址（如 `0xffff800000000000`），TTBR1 独立于 TTBR0；建立 `__pa/__va` 线性映射换算。
- 高风险大重构：全地址/全部绝对寻址/DTB 拷贝位置需迁移。
- 教学点：Linux 高低半布局、`__pa/__va`。

### C1 调度优化（优先级/CFS-lite）
- 就绪队列按优先级多级，或简单 CFS（`vruntime` 最小者先跑，时间片按权重）。
- 教学点：公平性、`vruntime`、调度类抽象。

### C2 可重入 / bottom-half
- 中断处理拆 top（快，关中断/锁）+ bottom（延迟，软中断/任务队列雏形）。
- 教学点：为何要延迟处理、硬中断 vs 软中断。

### C3 clone / 线程
- `clone` 带标志位（`CLONE_VM`/`CLONE_FS` 等），共享地址空间即线程；与 fork 对照。
- 教学点：进程 vs 线程、`task_struct` 与 `mm_struct` 分离。

### C4 pipe + waitqueue
- 先 `wait_queue`（通用 sleep/wakeup），再 `pipe`（环形缓冲 + 阻塞读/写）。
- 教学点：阻塞/唤醒原语、生产者-消费者、`schedule` 与 sleep。

### D1 syscall 面扩充
- `gettimeofday/times/dup/chdir` 等低风险补齐，逐个入 `sys_call_table`。

### D2 动态链接（远期）
- `PT_INTERP` 加载、`.so` 重定位、GOT/PLT。高风险，列为远期或不做。

### D3 用户栈多页
- 栈区记录 + 缺页自动扩展（对齐 P10 的缺页服务）。

### E1 lazy FPU
- `CPACR` 首用陷阱 + 惰性保存标志，替代 P6 的 eager。

### E2 定时器轮
- 单定时器 → 定时器链表/轮（`timer_list` + 到期回调 + 唤醒）。

## 建议优先级（候选，非承诺）

```
短期高价值（补齐内核基石）:  B1 mmap+VMA   C4 waitqueue+pipe
中期（设备/进程进阶）:      A1 设备模型   A2 virtio-blk  C3 clone   C1 调度优化
趣味分支:                   A3 framebuffer  E2 定时器轮
远期/可选:                  B2 内核高半    D2 动态链接
```

## 风险

- 每个选项独立评估；B2（内核高半）与 D2（动态链接）风险最高，启动前需单独 spike。
- 选项间存在依赖：C4 pipe 依赖 waitqueue；B1 mmap 依赖 VMA；A2 依赖 A1 或直接裸接。
