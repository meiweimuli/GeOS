## 0. 地基：栈、异常向量、串口、kprintf

- [x] 0.1 在 `linker.ld` 的 `.bss` 中预留 64KB 内核栈区（定义 `stack_bottom`/`stack_top`），并讲解栈向下生长与 RAM 布局的关系；验证：`kernel.elf` 的 `.bss` 段包含该符号。
- [x] 0.2 修改 `boot.S`：把 `sp` 设为 `stack_top`（取代 `mov sp, x1` 的危险写法），讲解为什么当前写法会写进设备 MMIO 区；验证：用 QEMU 启动后内核仍正常打印，且后续加深栈使用不崩溃。
- [x] 0.3 新建 `vectors.S`：定义 2KB 对齐的 16 入口异常向量表（sync/IRQ/FIQ/SError × EL1-SP0/EL1-SP1/EL0-AArch64/EL0-AArch32），逐入口讲解分组选择逻辑；验证：`nm` 能看到 `exception_vectors` 符号且地址 2KB 对齐。
- [x] 0.4 在 `boot.S` 早期用 `msr VBAR_EL1, x0` + `isb` 安装向量表，讲解 `VBAR_EL1` 与 x86 `MSR_LSTAR` 的对应关系；验证：触发一个故意的同步异常（如非法指令）后内核打印诊断而非静默卡死。
- [x] 0.5 实现统一异常 C 处理函数（保存 `pt_regs` 式现场 → 打印异常类型/地址 → halt），逐行讲解现场保存与 `eret` 返回；验证：内核崩溃时能输出可读的现场信息。
- [x] 0.6 改造 PL011 输出：读取 `FR`（偏移 0x18）并等待 `TXFF`（bit5）清零后再写 `DR`，讲解 MMIO 状态轮询范式；验证：连续大量字符无丢失、无卡死。
- [x] 0.7 实现 `kprintf`（支持 `%d/%u/%x/%p/%s/%c`，用 `<stdarg.h>` 的 `va_list`），讲解可变参数与格式串解析；验证：打印数值/地址/字符串均正确。
- [x] 0.8 为 Phase 0 全部新增/修改代码撰写逐行中文讲解文档（对应 spec "Phase 0 — Learning documentation"）；验证：讲解文档随代码一起提交。

## 1. 内存管理：DTB、页分配器、开 MMU、堆

- [x] 1.1 在 `boot.S` 中把 QEMU 传入的 DTB 指针（约定寄存器）保存并传给 `kernel_main`，讲解 ARM64 启动约定与设备树作用；验证：能读到一个看起来合法的 DTB 指针。
- [x] 1.2 实现 DTB 解析（至少提取 `/memory` 的基址与大小），讲解设备树结构；验证：打印出的 RAM 范围与 QEMU 配置一致（如 0x40000000 起）。
- [x] 1.3 实现物理页帧分配器（位图或空闲链表，4KiB/页），讲解 `struct page`/`mem_map` 思想；验证：分配 N 页得到不重叠物理地址，释放后可再生用。
- [x] 1.4 建立初始页表并开启 MMU（`TTBR1_EL1`：内核 identity/线性映射 + 保留串口映射），讲解 `__pa`/`__va`、页表描述符层级；验证：开 MMU 后下一条指令仍正确执行，且串口仍可用。
- [x] 1.5 实现内核堆（`kmalloc`/`kfree`，可先用简单空闲链表或 buddy），讲解在页分配器之上构建；验证：分配/释放小块内存不越界、不漏。
- [x] 1.6 为 Phase 1 全部代码撰写逐行中文讲解；验证：讲解随代码提交。

## 2. 中断：GIC、EL1 定时器、异常分发

- [x] 2.1 实现 GIC 驱动（探测 QEMU `virt` 的 GIC 版本、使能 CPU 接口与分发器），讲解中断控制器角色；验证：能成功 `probe` 并使能。
- [x] 2.2 配置 EL1 物理定时器周期性触发，讲解 ARM 通用定时器；验证：能产生周期性定时器中断。
- [x] 2.3 在异常分发中区分 sync 与 IRQ（扩展 Phase 0 向量表），讲解异步/同步异常差异；验证：定时器 IRQ 进入 IRQ 处理路径，svc 进入 sync 路径。
- [x] 2.4 为 Phase 2 全部代码撰写逐行中文讲解；验证：讲解随代码提交。

## 3. 进程：task_struct、上下文切换、调度器

- [x] 3.1 定义线程控制块（寄存器现场、内核栈、状态、所属地址空间），讲解与 Linux `task_struct` 的对应；验证：结构体可被分配。
- [x] 3.2 为每个线程分配私有内核栈，讲解"每线程私有内核栈"与 `sp_el0`；验证：多线程时各自栈互不干扰。
- [x] 3.3 实现上下文切换（保存/恢复 GP 寄存器、切换 `sp_el0`、按需切换 `TTBR0_EL1`），讲解与 chat 里 `pt_regs`/内核栈的关系；验证：能从线程 A 切到线程 B 再切回，状态不丢。
- [x] 3.4 实现轮转调度器，由定时器中断驱动抢占，讲解"调度基本单位是线程"；验证：两个死循环线程都能被观察到交替运行。
- [x] 3.5 为 Phase 3 全部代码撰写逐行中文讲解；验证：讲解随代码提交。

## 4. 用户态 + 系统调用

- [x] 4.1 实现从 EL1 降到 EL0 的机制（构造用户态现场并 `eret`），讲解 EL0/EL1 隔离；验证：一段简单用户代码在 EL0 运行且不能访问内核地址。
- [x] 4.2 定义 `svc` 系统调用 ABI（参数 `x0–x7`、调用号 `x8`、返回 `x0`），讲解与 x86 `syscall`/`rax` 的同构；验证：用户态 `svc #0` 能进入内核处理。
- [x] 4.3 实现 `write`（串口）、`exit`、`getpid` 三个系统调用，讲解查表分发（`sys_call_table`）；验证：用户程序通过 syscall 打印并正确退出。
- [x] 4.4 为 Phase 4 全部代码撰写逐行中文讲解；验证：讲解随代码提交。

## 5. 进程模型：ELF 加载、fork、exec、wait

- [x] 5.1 实现 ELF 加载器（解析头、映射可加载段、建用户栈/argv），讲解 ELF 与地址空间；验证：加载一个 ELF 用户程序并能跑到其入口。
- [x] 5.2 实现 `fork`（复制地址空间与现场，返回不同 PID），讲解"子进程只有调用者一个线程"陷阱；验证：父子各自独立运行、返回值区分。
- [x] 5.3 实现 `exec`（丢弃旧映像、加载新程序），讲解"夺舍"语义；验证：调用 exec 后进程运行新程序。
- [x] 5.4 实现 `wait`/`exit` 与孤儿收养（init 进程回收），讲解 PID 1 孤儿院角色；验证：父退出后子被 init 收养并可回收。
- [x] 5.5 为 Phase 5 全部代码撰写逐行中文讲解；验证：讲解随代码提交。
## 6. 移交说明

> Phase 6（framebuffer/initramfs）与 Phase 7（信号/COW/SMP）已从本 change 移除，
> 重新规划为以"跑真程序"为北向标的独立 per-phase changes：
> - `geos-p6-userland`（用户态地基：缺页→杀进程、ABI 初始栈、FPU、brk、copy_from_user、sys_call_table）
> - `geos-p7-minlibc`（最小 C 库：crt0/printf/malloc/string/syscall 桩）
> - `geos-p8-initramfs-vfs`（initramfs + 极简 VFS：open/read/write/close/execve(path)）
> - `geos-p9-signals`（信号：kill/signal/sigaction/sigreturn/屏蔽字/默认动作）
> - `geos-p10-cow`（COW fork + 页引用计数 + demand paging）
> - `geos-p11-smp`（自旋锁→唤醒核→per-cpu rq→SGI→负载均衡）
> - 原 framebuffer 降为 P12 可选（`geos-p12-optional`）。
> 详见这些 change 的 proposal 与 tasks。
