# GeOS Phase 3 详解：抢占式多线程

> 本阶段让内核从"能产生心跳"升级为"能并发运行多个线程"。
> 对应《操作系统》里：线程是调度单元、私有内核栈、上下文切换、时钟抢占。

---

## 0. 与 phase2 的差异

| 维度 | phase2 | phase3（本阶段） | 原因 |
|------|--------|-------------------|------|
| 新增 `task_struct` | 无 | `proc.h/c` `cpu_context{x19-x28,fp,sp,pc} + task_struct{state,tid,stack}` | 线程控制块 |
| 上下文切换 | 无 | `sched.S` `cpu_switch_to`（仅 callee-saved） + `thread_start` 跳板 `daifclr` 开中断 | 切换核心 |
| 调度器 | 无 | `schedule` 轮转，`tick` 驱动，`thread_entry_wrapper→thread_exit` 回收 | 抢占 |
| EOIR 顺序 | `handle_irq` 单路径 EOIR 在末尾 | 时钟路径 `timer_reload; EOIR; schedule; return`（非时钟仍末尾 EOIR） | `iar` 在旧栈，先确认再切栈 |
| 栈回收 UAF 修复 | 无（无线程退出） | `thread_exit` 把栈记入 `zombie_stack`，切走后由新线程 `reap_zombie_stack` 回收，不在运行中的栈上 free | 避免 use-after-free |
| 调度重入保护 | 无 | `thread_exit`/`thread_yield` 用 `irq_disable`/`irq_enable` 包裹 `schedule` | 防 IRQ 重入损坏轮转 |
| heap OOM | `kmalloc` 失败无限递归 | `add_page` 返回是否成功，失败即返回 NULL | 物理页耗尽不爆栈 |

---

## 1. 线程控制块（`proc.h`）

```c
struct cpu_context { x19-x28, fp, sp, pc }; /* 仅 callee-saved，符合 AAPCS64 */
struct task_struct { cpu_context, state, tid, stack };
```
`state 0空闲/1可运行/2运行中`，`stack` 为 `alloc_page()` 的 4K 页，`MAX_TASKS 8`。

---

## 2. 上下文切换（`sched.S`）

```asm
cpu_switch_to: /* x0=prev,x1=next */ mov x2,sp; stp x19..x28,fp,sp,lr; ldp ...; mov sp,x2; ret
thread_start:  msr daifclr,#2; mov x0,x19; bl thread_entry_wrapper /* x19 存线程函数 */
```
* `thread_create` 设 `sp=栈顶 & ~15, pc=thread_start, x19=fn`。
* `thread_start` 的 `daifclr` 必须：IRQ 入口时 `DAIF.I=1`，新线程若不显式开中断则永远收不到时钟。

---

## 3. 调度（`proc.c`）

* `proc_init` 把当前流设为 `tid 0 RUNNING`，`sp` 复用 `stack_top`。
* `schedule` 从 `current` 下一个找 `RUNNABLE` 轮转，`prev RUNNING→RUNNABLE, next→RUNNING, current=next, cpu_switch_to(prev,next)`。
* `thread_entry_wrapper` 调 `fn` 后 `thread_exit` `free_page(stack)` 并再次 `schedule`。

---

## 4. 中断栈复用与 EOIR 顺序（踩坑）

* **坑1 向量表溢出**（phase2 已修）：表内 `mov+b` + 表外桩，桩内 `ldr x1,[sp,#8]` 恢复槽位号。
* **坑2 EOIR 在切换后**：`iar` 是局部变量在旧线程栈；先 `schedule` 再 `EOIR` 时新线程读到垃圾值，GIC 永不确认。修正为时钟路径先 `EOIR` 再 `schedule`。
* **坑3 新线程 DAIF**：见 `thread_start`。

---

## 5. 编译与运行（.bin）

### Windows (PowerShell / CMD)
```powershell
aarch64-elf-as boot.S -o boot.o
aarch64-elf-as vectors.S -o vectors.o
aarch64-elf-as sched.S -o sched.o
aarch64-elf-gcc -c uart.c -o uart.o -std=gnu99 -ffreestanding -O2 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -c kprintf.c -o kprintf.o -std=gnu99 -ffreestanding -O2 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -c dtb.c -o dtb.o -std=gnu99 -ffreestanding -O2 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -c mm.c -o mm.o -std=gnu99 -ffreestanding -O2 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -c heap.c -o heap.o -std=gnu99 -ffreestanding -O2 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -c gic.c -o gic.o -std=gnu99 -ffreestanding -O2 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -c timer.c -o timer.o -std=gnu99 -ffreestanding -O2 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -c irq.c -o irq.o -std=gnu99 -ffreestanding -O2 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -c proc.c -o proc.o -std=gnu99 -ffreestanding -O2 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -c kernel.c -o kernel.o -std=gnu99 -ffreestanding -O2 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -T linker.ld -o kernel.elf -ffreestanding -nostdlib boot.o vectors.o sched.o uart.o kprintf.o dtb.o mm.o heap.o gic.o timer.o irq.o proc.o kernel.o -lgcc
aarch64-elf-objcopy -O binary kernel.elf kernel.bin
qemu-system-aarch64 -M virt -cpu cortex-a53 -nographic -kernel kernel.bin
```

### macOS / Linux
```bash
aarch64-elf-as boot.S -o boot.o
aarch64-elf-as vectors.S -o vectors.o
aarch64-elf-as sched.S -o sched.o
aarch64-elf-gcc -c uart.c -o uart.o -std=gnu99 -ffreestanding -O2 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -c kprintf.c -o kprintf.o -std=gnu99 -ffreestanding -O2 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -c dtb.c -o dtb.o -std=gnu99 -ffreestanding -O2 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -c mm.c -o mm.o -std=gnu99 -ffreestanding -O2 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -c heap.c -o heap.o -std=gnu99 -ffreestanding -O2 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -c gic.c -o gic.o -std=gnu99 -ffreestanding -O2 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -c timer.c -o timer.o -std=gnu99 -ffreestanding -O2 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -c irq.c -o irq.o -std=gnu99 -ffreestanding -O2 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -c proc.c -o proc.o -std=gnu99 -ffreestanding -O2 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -c kernel.c -o kernel.o -std=gnu99 -ffreestanding -O2 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -T linker.ld -o kernel.elf -ffreestanding -nostdlib boot.o vectors.o sched.o uart.o kprintf.o dtb.o mm.o heap.o gic.o timer.o irq.o proc.o kernel.o -lgcc
aarch64-elf-objcopy -O binary kernel.elf kernel.bin
qemu-system-aarch64 -M virt -cpu cortex-a53 -nographic -kernel kernel.bin
```

实际 QEMU 输出（100ms 一次抢占，轮转）：
```
Hello GeOS Phase 3!
threads created
scheduler on
[IDLE]...[T1]...[T2]...[IDLE]...[T1]...
```
`[IDLE]/[T1]/[T2]` 交替，证明私有栈、上下文恢复、时钟抢占与 EOIR 顺序均正常。
