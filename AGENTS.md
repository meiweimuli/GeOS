# GeOS 项目指令

本文件是 GeOS（学习型 ARM64 操作系统教学项目）的**硬性约束**，适用于所有实施、review、文档工作。任何 agent 在修改本项目代码前必须遵守；若与工作流提示冲突，以本文件为准并说明。

## 项目本质

- GeOS 的目的**首先是教学**，其次才是产物：每个 phase 的可读性、可解释性优先级高于代码简洁或性能优化。
- 内核演进：phase0–5（裸机→MMU/中断/调度/进程）已完成，phase6–11 以 OpenSpec change 形式逐 phase 实施（用户态地基、minilibc、VFS/initramfs、信号、COW/demand paging、SMP），phase12 为可选项目录。

## 注释纪律（不可妥协）

- **每个 phase 新增/修改的每个 `.c`/`.h`/`.S` 文件、每个函数、每个关键代码块，都必须有中文逐行注释。**
- 注释解释"这行在做什么、为什么这么做"，不是复述代码。
- 注释密度不得随实现迭代而削减：**apply 时注释数量只增不减**；改动既有代码时保留并更新原有注释。
- 汇编关键段（异常向量、上下文保存/恢复、cpu_switch_to 等）必须逐条指令注释。
- 注释必须**准确**：位编码、寄存器值、编码含义要与实际一致（曾出现把 `0x04` 误注为 Device-nGnRnE（实为 nGnRE）、把描述符类型编码误写为 `01/10/11`（`10` 非有效编码）的笔误），发现矛盾立即修正并同步文档。
- 注释风格统一 `/* */`，与文件内已有缩进/顶格风格一致。

## 文档纪律

- 每个 phase 交付 `phaseN.md`：差异表 + 每个新增/修改代码块的逐行中文讲解 + Windows/macOS 运行命令 + 真实 QEMU 输出。**文档与代码同步提交，不允许"先码后补"或缩水。**
- **验收指标（apply 时必须核对）**：phase 文档的讲解代码块数量 ≥ 该 phase 新增/修改的文件数量；不得以"代码已经很清楚"为由省略讲解。
- 能力/机制的知识沉淀同步进 `KNOWLEDGE.md`（结构见该文件目录）；每个 change 的 tasks 必须包含"更新 `KNOWLEDGE.md`"任务（通用知识定位，见下节）。

## KNOWLEDGE.md 定位与编辑规范

- **定位**：`KNOWLEDGE.md` 是**通用知识参考书**，讲原理层通用机制（ARM64/ELF/DTB/OS 原理/调试等），**不写 GeOS 具体实现**。三份文档分工：`KNOWLEDGE.md`=通用知识 + `file:line` 回查 / 各 `phaseN.md`=项目逐行讲解 / `openspec/changes/`=阶段计划。
- **项目引用规范**：统一写 `phaseN/file[:line]`。跨多阶段演进的文件（`boot.S`、`mm.c`、`proc.c`、`sched.S`、`vectors.S`、`irq.c`、`elf.c` 等）以**最新实现（phase5）**为准；仅当说明某特性首次引入的阶段时才用对应 phase（如 GIC 初始化 `phase2/gic.c`）。
- **缩写全称**：简称寄存器/术语（如 `SPSR`、`TCR`、`GICD`、`DR`）在**首次正式提及**时必须给出完整名称（英文全称 + 中文），后续出现不再重复。
- **准确性**：文档内容与代码/硬件事实必须一致；发现注释或文档与实际值不符（如 `0x04` 是 Device-nGnRE 而非 nGnRnE、描述符低 2 位 `10` 不是有效编码），必须修正并同步项目代码注释。

## 验证纪律

- 每完成一批改动必须 `make && qemu` 实测，输出的关键行需与 phaseN.md 记录一致。
- 不引入未经验证的行为；演示程序必须真的在 QEMU 上跑通。

## 构建/运行速查

- 工具链：`aarch64-elf-gcc/as/ld/objcopy` + `qemu-system-aarch64 -M virt -cpu cortex-a53`。
- 构建：进入对应 phase 目录 `make`；运行 `qemu-system-aarch64 -M virt -cpu cortex-a53 -kernel kernel.bin -nographic`（SMP 阶段加 `-smp 2`）。
