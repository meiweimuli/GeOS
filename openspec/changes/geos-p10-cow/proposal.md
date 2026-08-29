## Why

Phase 5 的 `fork` 全量复制用户页（`proc.c sys_fork` 逐页 alloc + copy + map），Phase 6 的缺页路径只会"杀进程"。真实内核用写时复制（COW）让 fork 秒回：父子共享只读页，首次写时才复制。本 change 把 fork 从"复制"改"共享+缺页复制"，并顺带引入物理页引用计数（COW 的隐藏需求）与 demand paging（懒加载），让缺页路径从"杀"升级为"服务"——这是虚拟内存规划（P6 缺页引擎 → P10 主战场）的落地。

## What Changes

- 引入 `struct page` 物理页元数据（refcount），页分配/释放按引用计数管理。
- `fork` 改 COW：共享页置只读 + PTE 软件 COW 位，写缺页时分配新页、复制、改可写。
- 缺页处理服务化：`handle_exception` 用户 abort 分支先查"能否解决"（COW 复制页 / demand paging 分配页），解决则返回重试；不能解决再走信号/终止（P6/P9）。
- demand paging：ELF 加载只建映射不分配页，首次访问缺页分配（懒加载）。
- 释放语义修正：`free_user_pgdir` 按 refcount 释放共享页，不误放其他进程仍在用的页。
- 演示：fork 后父子各自写共享初始页互不影响；统计物理页节省量；懒加载缺页计数。

## Capabilities

### New Capabilities
- `geos-vm`: 内核虚拟内存能力——物理页元数据与引用计数、写时复制 fork、按需调页（demand paging）、以及把缺页从"终止进程"升级为"服务缺页"的解析路径。这是内存管理子系统的深化。

### Modified Capabilities
- `geos-kernel`: 在既有需求上新增 Phase 10（虚拟内存深化）需求——fork 语义从复制改为 COW、缺页处理从终止改为服务（COW/demand paging）、共享页释放语义。delta spec 追加到 `openspec/specs/geos-kernel/spec.md`。

## Impact

- **代码**（基于 phase9）：
  - `mm.c`：新增 `struct page`（refcount）+ `get_page`/`put_page`；页分配器改为维护页元数据。
  - `proc.c`：`sys_fork` 改 COW（共享页只读 + COW 位）；`free_user_pgdir` 改 refcount 语义。
  - `kernel.c handle_exception`：用户写缺页分支（COW/demand paging 服务，解决后重试指令）。
  - `elf.c`：加载改为只建 VMA/映射不分配页（demand paging）。
  - `user/`：COW 演示程序。
- **约定**：PTE 软件位（如 bit55）作 COW 标记；页引用计数语义（alloc=refcount 1，map 共享 +1，unmap -1）。
- **约束延续**：所有新代码附逐行中文讲解文档（Phase 10 文档）。
