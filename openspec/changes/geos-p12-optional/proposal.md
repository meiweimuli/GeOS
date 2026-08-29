## Why

P6–P11 已把 GeOS 从"跑汇编 demo"推进到"多核上运行自写 libc 程序、有文件系统、有信号、有 COW/demand paging 的真实内核雏形"。Phase 12 不是单一主题，而是**向真实内核继续前进的可选项目录**——每个选项独立成后续 change（各自再定 spec），本 change 只做探索与收录，不改变行为（故 `skip_specs: true`）。

## What Changes

**本 change 本身不实现任何功能**——它是一份"下一步方向"清单，供逐项评估、拆分、排期。每个可选项单独成为未来的 change proposal。

## 可选项目录（按主题分组）

### A. 设备与硬件抽象
- **设备模型（DT 驱动匹配）**：pl011/GIC/timer 从直接 MMIO 驱动改为 `bus/driver/device` 模型 + 设备树 `compatible` 匹配；引入 `irqdomain` 概念。教学点：Linux 驱动模型、"设备即树上的节点"。
- **virtio-blk 块设备**：真正的块设备驱动（MMIO→中断→virtqueue 描述符环），为真 FS 铺路。教学点：DMA、描述符环、真实设备协议。
- **framebuffer 图形输出**：读取 DTB 的 framebuffer 节点，像素级绘制字形/线条（原 geos-kernel-build 6.1）。教学点：ARM 无 VGA 文本模式、直接显存写入。

### B. 虚拟内存进阶
- **mmap/munmap**：`mmap`（匿名/文件映射）与 `munmap` 系统调用，配合 VMA 区域抽象（把 P10 的 brk/栈/代码区记录升级为真正的 VMA 链表）。教学点：地址空间即区域列表、`mmap` 与 fault 联动。
- **VMA 区域抽象**：独立于 mmap，把 P6/P10 的"区域记录"整合为 `struct vm_area`（链表 + 权限 + 类型）。教学点：Linux `vm_area_struct`。
- **内核高半布局**：内核链接到高地址（`0xffff...`）、TTBR1 真正独立、`__pa/__va` 线性映射。教学点：Linux 地址空间布局、内核/用户空间分离的本质。

### C. 调度与进程进阶
- **调度优化（优先级/CFS-lite）**：从固定轮转升级为优先级队列或简单的 CFS（按虚拟运行时间最小者）。教学点：调度公平性、`vruntime`。
- **可重入中断/bottom-half**：把"关中断+锁"细化为可重入处理或 deferred work（softirq/tasklet 雏形）。教学点：top/bottom half 拆分、为何要延迟处理。
- **clone / 线程**：`clone` 系统调用（共享地址空间的线程，与 fork 对比）。教学点：进程 vs 线程、`CLONE_VM` 等标志。
- **pipe / IPC**：`pipe` 系统调用 + 等待队列（阻塞读）。教学点：进程间通信、生产者-消费者同步、waitqueue 机制。
- **等待队列**：独立于 pipe 的通用 `wait_queue`（sleep/wakeup）。教学点：阻塞、唤醒、`schedule` 与 sleep 的关系。

### D. 系统调用与用户态
- **syscall 面扩充**：`gettimeofday`/`times`/`dup`/`chdir` 等常见调用补齐。教学点：POSIX 面增长。
- **动态链接（ELF 解释器）**：`PT_INTERP`/`.so` 加载。教学点：链接器与加载器分界（**高风险，可列为远期**）。
- **argv/envp 多页栈**：突破单页用户栈限制，栈按需增长。教学点：栈区动态扩展、缺页联动。

### E. 其他
- **lazy FPU（惰性保存）**：从 P6 的 eager 改 lazy（首用 trap + 惰性存/恢复）。教学点：FP 现场开销、lazy context。
- **hrtimer/定时器轮**：从单定时器到定时器列表/轮。教学点：定时器管理、到期唤醒。
- **TUI/终端仿真**：结合 framebuffer 做简单终端（字符+光标）。教学点：终端抽象、输入（键盘）驱动。

## Capabilities

### New Capabilities
<!-- None — 本 change 不实现功能（skip_specs: true）。每个可选项将来作为独立 change 创建各自能力。 -->

### Modified Capabilities
<!-- None — 本 change 不改变既有行为。 -->

## Impact

- **代码**：本 change 不改任何代码。
- **流程**：为后续每个选定项建立独立 change（沿用 P6–P11 的一 change 一 phase 模式）；每项保留"逐行中文讲解"教学约束。
- **建议的候选优先级**（供评估，非排期承诺）：短期高价值 = mmap+VMA（补齐虚拟内存）、waitqueue+pipe（同步/IPC 基石）；中期 = 设备模型+virtio-blk（真 FS/驱动）、clone、调度优化；图形类（framebuffer/TUI）作为趣味分支；动态链接列为远期。
