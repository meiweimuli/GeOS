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
/* void cpu_switch_to(prev, next)：x0=prev, x1=next
   只保存 callee-saved（x19-x29, sp, lr），x0-x18 由调用约定负责。
   偏移与 struct cpu_context 一一对应：
   x19@0 x20@8 x21@16 x22@24 x23@32 x24@40 x25@48 x26@56 x27@64 x28@72
   fp@80 sp@88 pc@96                                            */
cpu_switch_to:
    mov  x2, sp                   /* stp 不能直接存 sp，借 x2 暂存 */
    stp  x19, x20, [x0, #0]       /* 存 prev 的 x19,x20 → @0,@8 */
    stp  x21, x22, [x0, #16]      /* ... 每组 16 字节递进 ... */
    stp  x23, x24, [x0, #32]
    stp  x25, x26, [x0, #48]
    stp  x27, x28, [x0, #64]
    stp  x29, x2,  [x0, #80]      /* fp + sp → @80,@88 */
    str  x30,      [x0, #96]      /* LR(返回地址) → @96(pc) */
    ldp  x19, x20, [x1, #0]       /* 恢复 next 的寄存器 */
    ... ldp x21..x28 ... 
    ldp  x29, x2,  [x1, #80]      /* next.fp → x29, next.sp → x2 */
    ldr  x30,      [x1, #96]      /* next.pc → x30（跳转目标） */
    mov  sp, x2                   /* 切内核栈到 next */
    ret                           /* 跳到 next 上次停下的地址 */

thread_start:                     /* 新线程首次切入从这里开始 */
    bl   reap_zombie_stack        /* 回收上一个退出线程的栈页 */
    msr  daifclr, #2             /* 清 DAIF.I：开中断 */
    mov  x0, x19                 /* 线程函数地址 → x0 */
    bl   thread_entry_wrapper     /* 进入 C 包装 */
```
* `thread_create` 设 `sp=栈顶 & ~15, pc=thread_start, x19=fn`。
* `thread_start` 首行 `bl reap_zombie_stack`：新线程首次切入时回收上一个退出线程的栈页（详见 §3）。
* `thread_start` 的 `daifclr` 必须：IRQ 入口时 `DAIF.I=1`，新线程若不显式开中断则永远收不到时钟。

---

## 3. 调度与线程退出（`proc.c`）

* `proc_init` 把当前流设为 `tid 0 RUNNING`，`sp` 复用 `stack_top`。
* `schedule` 从 `current` 下一个找 `RUNNABLE` 轮转，`prev RUNNING→RUNNABLE, next→RUNNING, current=next, cpu_switch_to(prev,next)`；切换完成返回后调用 `reap_zombie_stack` 回收上一退出线程的栈。
* `thread_exit`（修复 use-after-free）：**不再在运行中的栈上 `free_page`**。流程：
  1. `current->state = 0`（不再可调度）；
  2. 把 `current->stack` 记入全局 `zombie_stack`；
  3. `irq_disable()` 后 `schedule()` 切走（旧栈已无人使用）；
  4. 由切到的下一位线程在 `schedule` 返回点或 `thread_start` 调 `reap_zombie_stack()` 真正 `free_page`。
  这样避免"仍在运行该栈时释放它"，一旦此时定时器 IRQ 压栈会写进已释放/已重新分配页。
* `thread_yield` 用 `irq_disable()/irq_enable()` 包裹 `schedule`，防止普通上下文调度被 IRQ 重入而损坏轮转状态（IRQ 路径的 `schedule` 因异常入口自动屏蔽 I 位，无需包裹）。
* `thread_entry_wrapper` 调 `fn` 后进入 `thread_exit`。

---

## 4. 中断栈复用与 EOIR 顺序（踩坑）

* **坑1 向量表溢出**（phase2 已修）：表内 `mov+b` + 表外桩，桩内 `ldr x1,[sp,#8]` 恢复槽位号。
* **坑2 EOIR 在切换后**：`iar` 是局部变量在旧线程栈；先 `schedule` 再 `EOIR` 时新线程读到垃圾值，GIC 永不确认。修正为时钟路径先 `EOIR` 再 `schedule`。
* **坑3 新线程 DAIF**：见 `thread_start`。
* **坑4 x1/x2 不保真**（phase2 遗留，本阶段沿用、phase6 修复）：入口 `mov x1,#slot` 先于 `SAVE_REGS`，且 `RESTORE_REGS` 用 x1/x2 装 ELR/SPSR 后未重载，IRQ 折返时 x1=PC、x2=PSTATE。详见 `phase2.md` §3 的"已知局限"；修复见 `phase6/vectors.S:80-84`。

---

## 5. 编译与运行（.bin）

### Windows (PowerShell / CMD)
```powershell
aarch64-elf-gcc -g -c boot.S -o boot.o
aarch64-elf-gcc -g -c vectors.S -o vectors.o
aarch64-elf-gcc -g -c sched.S -o sched.o
aarch64-elf-gcc -c uart.c -o uart.o -g -std=gnu99 -ffreestanding -O0 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -c kprintf.c -o kprintf.o -g -std=gnu99 -ffreestanding -O0 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -c dtb.c -o dtb.o -g -std=gnu99 -ffreestanding -O0 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -c mm.c -o mm.o -g -std=gnu99 -ffreestanding -O0 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -c heap.c -o heap.o -g -std=gnu99 -ffreestanding -O0 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -c gic.c -o gic.o -g -std=gnu99 -ffreestanding -O0 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -c timer.c -o timer.o -g -std=gnu99 -ffreestanding -O0 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -c irq.c -o irq.o -g -std=gnu99 -ffreestanding -O0 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -c proc.c -o proc.o -g -std=gnu99 -ffreestanding -O0 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -c kernel.c -o kernel.o -g -std=gnu99 -ffreestanding -O0 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -g -T linker.ld -o kernel.elf -ffreestanding -nostdlib boot.o vectors.o sched.o uart.o kprintf.o dtb.o mm.o heap.o gic.o timer.o irq.o proc.o kernel.o -lgcc
aarch64-elf-objcopy -O binary kernel.elf kernel.bin
qemu-system-aarch64 -M virt -cpu cortex-a53 -nographic -kernel kernel.bin
```

### macOS / Linux
```bash
aarch64-elf-gcc -g -c boot.S -o boot.o
aarch64-elf-gcc -g -c vectors.S -o vectors.o
aarch64-elf-gcc -g -c sched.S -o sched.o
aarch64-elf-gcc -c uart.c -o uart.o -g -std=gnu99 -ffreestanding -O0 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -c kprintf.c -o kprintf.o -g -std=gnu99 -ffreestanding -O0 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -c dtb.c -o dtb.o -g -std=gnu99 -ffreestanding -O0 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -c mm.c -o mm.o -g -std=gnu99 -ffreestanding -O0 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -c heap.c -o heap.o -g -std=gnu99 -ffreestanding -O0 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -c gic.c -o gic.o -g -std=gnu99 -ffreestanding -O0 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -c timer.c -o timer.o -g -std=gnu99 -ffreestanding -O0 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -c irq.c -o irq.o -g -std=gnu99 -ffreestanding -O0 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -c proc.c -o proc.o -g -std=gnu99 -ffreestanding -O0 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -c kernel.c -o kernel.o -g -std=gnu99 -ffreestanding -O0 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -g -T linker.ld -o kernel.elf -ffreestanding -nostdlib boot.o vectors.o sched.o uart.o kprintf.o dtb.o mm.o heap.o gic.o timer.o irq.o proc.o kernel.o -lgcc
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
