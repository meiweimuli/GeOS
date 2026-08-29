## Context

GeOS Phase 5 的 `sys_fork`（`proc.c`）全量复制用户页（逐页 `alloc_page`+copy+`map_page`），并已用 `copied[]` 做回滚。Phase 6 用户缺页路径只能"杀进程"（P9 后经信号）。本 change 是虚拟内存规划的主战场：把 fork 改 COW、缺页升级为服务（COW/demand paging）、引入页引用计数。

相关既有物：
- `phase5/proc.c sys_fork`：现为全量复制 + copied 回滚。
- P6 `kernel.c handle_exception`：用户 abort → P9 信号路径（有 handler 派发、无则终止）。
- `phase5/mm.c`：空闲链表页分配器（`alloc_page` 返回即清零）、`free_user_pgdir`（遍历 L3 释放数据页）、`map_page`（L3 PTE，AP 位 `1UL<<6`=EL0 RW）。
- P5 `elf.c`：`elf_load` 现每段每页 `alloc_page`+`map_page`+拷贝（eager）。
- P6 `sys_execve`/`build_user_stack`；P9 信号已通。

## Goals / Non-Goals

**Goals:**
- `struct page` + refcount；`get_page`/`put_page` 语义贯穿分配/映射/释放。
- fork = 共享只读 + COW 位（PTE 软件位）；写缺页 → 分配/复制/改可写 → 重试。
- demand paging：ELF 加载只建映射不分配页；首访缺页分配。
- `free_user_pgdir` 按 refcount 释放共享页。

**Non-Goals:**
- 不做 mmap/munmap syscall、不做 VMA 区域抽象（仍最小区域记录）。
- 不做 swap/换页（无块设备）。
- 不做内核页的 COW（只服务用户页）。
- 不做多级页表的按需分配（L3 仍 eager，仅数据页 lazy——教学折中）。

## Decisions

### D1: struct page 用紧凑数组 + 映射函数
`struct page { int refcount; }`，数组 `mem_map[]` 从 `ram_base` 起的每 4KB 页一个；`__pfn_to_page`/`__page_to_pfn` 换算。页分配器空闲链表仍保留，但分配时 `refcount=1`，`free_page` 断言 refcount==0。
- **替代**：仅给共享页建链表记录。弃：refcount 语义是 COW 释放正确性的根基（spec 已要求"refcount 到 0 才归还"）。

### D2: COW 用 PTE 软件位 + AP 只读
L3 PTE 的未用高位（如 bit55）作 `PTE_COW`。fork 复制页表时：共享页清 `AP_RW`（置只读）+ 置 `PTE_COW` + `get_page`；写缺页（EC 0x24 且写 + PTE_COW）→ `alloc_page`+copy+改回可写+清 COW 位+`put_page` 共享页。
- **替代**：用 read-only + 页表项类型判断。弃：软件位是 Linux 真实做法（`_PAGE_COW`），也是 PTE 未用位的教学点。
- **注意**：fork 只对用户可写页做 COW；只读页（.rodata）本就共享只读，无需 COW。

### D3: 缺页服务统一入口，先服务后终止
`handle_exception` 用户 abort 分支改为 `handle_page_fault`：先判 COW（写+COW 位）→ 服务；再判 demand（映射存在但未分配页）→ 分配；否则交信号/终止路径（P9）。
- **替代**：COW/demand 各自散落分支。弃：统一入口是虚拟内存的核心教学点（"缺页引擎"），P6 已留此设计（D1"先杀后服务"）。
- **服务后重试**：改页表 + `tlbi` + 返回原 EC 路径（`regs->pc` 不推进），`RESTORE_EL0` 后指令重放。

### D4: demand paging 的"映射记录"与数据来源
ELF 加载时把段记录进进程的"待载页表"（`struct pending_page { vaddr, file_off, len }` 数组），不分配页；首访缺页时查记录 → `alloc_page`+拷贝（含零填充）。exec 前把 `regs->pc` 指向入口，首条取指即触发。
- **替代**：eager 保留 + 仅 COW。弃：demand paging 是本 phase spec 明确需求，也是"缺页服务"的第二个实例。

### D5: free_user_pgdir 改 refcount 语义
`free_user_pgdir` 遍历时对每页 `put_page`（refcount--，到 0 才 `free_page`）；`struct page` 的 refcount 由 fork 的 `get_page`/COW 的 `put_page` 维护。
- **替代**：现行为直接 free 所有数据页。弃：会误放共享页（父子仍引用），是本 phase 要修的隐患（P5/P6 埋下）。

### D6: 位域与对齐用既有约定
PTE 组装沿用 `mm.c` 的 `ATTR_AF/SH/AP` 宏，新增 `PTE_COW (1UL<<55)`（AArch64 页描述符未用位，非 nG/Contiguous 等已定义位）。
- **替代**：用保留位段或扩展。弃：bit55 在页粒度下可用且不冲突。

## Risks / Trade-offs

- **[COW 后 tlb 未刷]** → 服务写缺页后必须 `tlbi`+`isb`（沿用现有三连），否则旧只读映射残留。
- **[demand paging 的 pending 记录内存/生命周期]** → 记录随 exec 重建、随进程销毁；文档说明与 VMA 的关系（P10 后待抽象）。
- **[refcount 泄漏/双重释放]** → 所有 `map_page`/`unmap` 配对 `get_page`/`put_page`；文档给出"引用计数定律"并配演示断言。
- **[只读页的 COW 排除]** → 对 .rodata/.text 只读页共享不 COW；演示程序需区分，文档讲解。
- **[首次取指触发 demand paging 的边界]** → `elf_load` 后 `pc` 指向入口但页未分配，取指缺页走同一条服务路径（EC 0x21 Instruction Abort 也纳入服务）。

## Migration Plan

在 phase9 目录基础上拷贝为 phase10。先 `struct page`/refcount → 再 fork 改 COW → 再接写缺页服务 → 再 demand paging → 最后 free_user_pgdir 语义修正。每步可 `make && qemu`，COW 演示为最终验收。

## Open Questions

- 无（软件位选择、eager L3/demand data、refcount 语义均在决策中定案）。
