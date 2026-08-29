## 1. 说明

> 本 change（geos-p12-optional）是"向真实内核前进的可选项目录"，不实现任何功能（skip_specs: true）。
> 下列任务全部标记为**占位/可选**：每个可选项将来被选定实施时，应**新建独立 change**（沿用 P6–P11 的一 change 一 phase 模式），把对应设计细化成正式 tasks。
> 本清单仅用于备忘各选项及其展开提示。
> 每个选定项的独立 change 任务中，必须包含"更新 `KNOWLEDGE.md`"任务：沉淀该选项涉及的**原理层通用知识**（不写 GeOS 实现细节，实现讲解归对应 phaseN.md），标注 `file:line` 回查源码，并登记进第 9 章阅读路线表。
> 每个选定项的独立 change 的文档任务，必须采用硬指标验收（对照 `AGENTS.md`）：用 `diff -rq phaseN-1/ phaseN/`（排除 kernel.bin 与构建产物）列出新增/修改文件清单；`phaseN.md` 讲解代码块数 ≥ 清单文件数；清单中每个文件都有对应讲解代码块；讲解为中文逐行、解释"做什么/为什么"；`make && qemu` 实测输出与文档一致。

## 2. 设备与硬件抽象（可选）

- [ ] A1 设备模型：pl011/GIC/timer 改 driver/device + DTB compatible 匹配；展开提示 → 新 change `geos-p12-device-model`。
- [ ] A2 virtio-blk 块设备：virtqueue 描述符环 + 中断驱动读写；展开提示 → 新 change `geos-p12-virtio-blk`（依赖 A1 或裸接）。
- [ ] A3 framebuffer 图形输出：读 DTB framebuffer 节点 + 点阵字库；展开提示 → 新 change `geos-p12-framebuffer`。

## 3. 虚拟内存进阶（可选）

- [ ] B1 mmap/munmap + VMA：`struct vm_area` 链表替换区域记录；`mmap`/`munmap` syscall；展开提示 → 新 change `geos-p12-mmap`（依赖 P10 缺页引擎）。
- [ ] B2 内核高半布局：TTBR1 独立 + 高地址链接 + `__pa/__va`；展开提示 → 新 change `geos-p12-higher-half`（高风险，先 spike）。

## 4. 调度与进程进阶（可选）

- [ ] C1 调度优化：优先级多级队列或 CFS-lite（vruntime）；展开提示 → 新 change `geos-p12-sched`.
- [ ] C2 可重入 / bottom-half：软中断/任务队列雏形；展开提示 → 新 change `geos-p12-bottom-half`.
- [ ] C3 clone / 线程：`CLONE_VM` 共享地址空间；展开提示 → 新 change `geos-p12-clone`.
- [ ] C4 pipe + waitqueue：通用 wait_queue + 环形缓冲管道；展开提示 → 新 change `geos-p12-pipe`（waitqueue 先行）。

## 5. 系统调用与用户态（可选）

- [ ] D1 syscall 面扩充：gettimeofday/times/dup/chdir 等；展开提示 → 直接并入相关 change 或独立小 change。
- [ ] D2 动态链接（远期）：PT_INTERP/.so/GOT/PLT；展开提示 → 高风险，单独评估。
- [ ] D3 用户栈多页：栈区按需扩展（缺页联动）；展开提示 → 并入 mmap/VMA change。

## 6. 其他（可选）

- [ ] E1 lazy FPU：首用 trap + 惰性保存；展开提示 → 独立小 change。
- [ ] E2 定时器轮：单定时器 → timer_list/轮；展开提示 → 并入 pipe（等待唤醒需要）或独立。

## 7. 备选优先级备忘

- [ ] 短期高价值：B1 mmap+VMA、C4 waitqueue+pipe。
- [ ] 中期：A1 设备模型、A2 virtio-blk、C3 clone、C1 调度优化。
- [ ] 趣味分支：A3 framebuffer、E2 定时器轮。
- [ ] 远期：B2 内核高半、D2 动态链接。
