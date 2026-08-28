# GeOS Phase 3 详解：抢占式多线程

> 本阶段让内核从"能产生心跳"升级为"能并发运行多个线程"。
> 对应《操作系统》里：线程是调度单元、私有内核栈、上下文切换、时钟中断抢占。

---

## 0. 文件

```
phase3/
├── proc.h/c   线程控制块与轮转调度
├── sched.S    cpu_switch_to + thread_start
├── irq.c      时钟中断中调用 schedule（已修正 EOIR 顺序）
├── kernel.c   创建 T1/T2，主线程变 IDLE
└── 其余同 phase2
```

---

## 1. 线程控制块（`proc.h`）

```c
struct cpu_context { x19-x28, fp, sp, pc }; // 仅 callee-saved
struct task_struct { cpu_context, state, tid, stack };
```

- 按 AAPCS64，`cpu_switch_to` 作为普通 C 函数调用，`x0-x18` 由编译器在调用前已保存，只需存 `x19-x29, sp, lr`。
- `state`：0 空闲/1 可运行/2 运行中；`stack` 为 `alloc_page()` 分配的 4KB 页。

---

## 2. 上下文切换（`sched.S`）

```asm
cpu_switch_to: // x0=prev, x1=next
  mov x2,sp; stp x19,x20,[x0,#0] ... str x30,[x0,#96]
  ldp x19,x20,[x1,#0] ... ldr x30,[x1,#96]; mov sp,x2; ret
thread_start: // 新线程首次切入
  msr daifclr,#2; mov x0,x19; bl thread_entry_wrapper
```

- `thread_create` 把新线程 `sp` 指向栈顶、`pc` 指向 `thread_start`、`x19` 存函数地址。
- 首次切入时 `daifclr` 开中断，否则新线程会继承 IRQ 屏蔽位而永远收不到时钟。

---

## 3. 调度（`proc.c`）

- `proc_init` 把当前执行流设为 tid 0，主栈即 Phase1 的 `stack_top`。
- `schedule` 从 `current` 下一个开始找 `RUNNABLE`，轮转；`prev RUNNING→RUNNABLE, next RUNNABLE→RUNNING, current=next; cpu_switch_to(prev,next)`。
- `thread_entry_wrapper` 调函数后 `thread_exit` 回收栈页。

---

## 4. 中断栈复用与 EOIR 顺序（踩坑）

- **坑1 向量表溢出**（Phase2 已修）：每入口 128 字节，完整 SAVE/RESTORE 需 160 字节，改为"表内 b + 表外桩"。
- **坑2 EOIR 在切换后**：`handle_irq` 中 `iar` 是局部变量，位于旧线程栈；若先 `schedule` 再 `EOIR`，新线程栈读到的是垃圾值，GIC 永远未确认，下次不触发。修正为 `timer_reload; EOIR; schedule; return`。
- **坑3 新线程 DAIF**：见 §2 `thread_start` 的 `daifclr`。

---

## 5. 编译与运行（.bin）

```bash
aarch64-elf-as boot.S -o boot.o
aarch64-elf-as vectors.S -o vectors.o
aarch64-elf-as sched.S -o sched.o
for f in uart kprintf dtb mm heap gic timer irq proc kernel; do
  aarch64-elf-gcc -c $f.c -o $f.o -std=gnu99 -ffreestanding -O2 -Wall -Wextra -mgeneral-regs-only
done
aarch64-elf-gcc -T linker.ld -o kernel.elf -ffreestanding -nostdlib boot.o vectors.o sched.o uart.o kprintf.o dtb.o mm.o heap.o gic.o timer.o irq.o proc.o kernel.o -lgcc
aarch64-elf-objcopy -O binary kernel.elf kernel.bin
qemu-system-aarch64 -M virt -cpu cortex-a53 -nographic -kernel kernel.bin
```

预期（100ms 一次抢占，轮转）：

```
threads created
scheduler on
[IDLE]...[T1]...[T2]...[IDLE]...[T1]...
```

`[IDLE]/[T1]/[T2]` 交替出现，证明私有栈、上下文恢复、时钟抢占均正常。
