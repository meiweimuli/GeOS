# GeOS Phase 4 详解：系统调用（SVC）

> 本阶段让线程通过 `svc #0` 陷入内核请求服务。
> 为保持简洁，RAM 暂保持 EL1 可读写（与 Phase 3 同），用户线程以内核线程形式演示 SVC 机制；真正的 EL0 隔离与独立页表将在 Phase 5 完成。

---

## 0. 与 phase3 的差异

| 维度 | phase3 | phase4（本阶段） | 原因 |
|------|--------|-------------------|------|
| 向量表 | `common_sync b .` 停机 | 改为 `SAVE; bl handle_exception; RESTORE; eret` 可返回 + 新增 `SAVE_EL0/RESTORE_EL0` 与 `common_sync_el0→handle_syscall` | SVC 需返回 |
| 异常 vs 中断 | `handle_exception` 直接 halt | `handle_exception` 识别 `EC=0x15` 走 `handle_syscall`，其余 halt | 区分 SVC |
| 系统调用 | 无 | `syscall.h/c` `write(64)/getpid(172)/exit(93)`，`x8=nr` `x0-2` 参数 `x0` 返回 | EL0→EL1 ABI |
| 进程 | `task_struct{stack}` 单栈 | `task_struct{kstack,ustack}` 双栈 + `thread_create_user`（本阶段备而未用）`ret_from_fork` | 为 EL0 准备 |
| 栈回收扩展 | phase3 单栈 `zombie_stack` | 继承 UAF 修复并扩为 `zombie_stacks` 队列，`reap_zombie_stack` 回收 kstack+ustack | 用户线程双栈同样安全 |
| 分配失败回滚 | `thread_create` 失败返回 -1 | `thread_create_user` 双栈任一失败即释放已分配页 | 防泄漏 |

---

## 1. SVC 机制（对应 x86 syscall）

* 用户：`x8=调用号, x0-x2=参数, svc #0, 结果在 x0`
* 硬件：`svc` 触发同步异常（`ESR.EC=0x15`），跳到 `VBAR_EL1+0x200`（EL1 同步）或 `0x400`（EL0 同步）
* 内核：`vectors.S` 保存现场 → `handle_exception` 识别 `EC=0x15` → 调 `handle_syscall` → 按 `x8` 分发 → 结果写回 `regs->x[0]` → `RESTORE+eret` 回用户

调用号沿用 Linux：64=write, 93=exit, 172=getpid。

---

## 2. 向量表改动

原 `common_sync` 为 `bl handle_exception; b .`，现 `common_sync_el1` 为 `SAVE_EL1; bl handle_exception; RESTORE_EL1`，对 SVC 返回，对其他异常 `while(1)`；新增 `EL0` 入口 `0x400 sync_el0 → SAVE_EL0; bl handle_syscall; RESTORE_EL0`。

**双栈现场保存（关键差异）**：异常发生时若在 EL1，`sp` 用的是 `SP_EL1`（内核栈），现场直接压在当前栈上；若在 EL0，用户 `sp` 存在独立的 **`sp_el0`**，CPU 会自动切到 `SP_EL1`：

```asm
/* SAVE_EL0（EL0 陷入）与 SAVE_EL1 几乎相同，唯一区别在 SP 的保存 */
SAVE_EL0:
    sub  sp, sp, #272            /* 在内核栈(SP_EL1)上预留现场区 */
    ... stp x0-x30 ...
    mrs  x1, sp_el0             /* 用户栈指针在 sp_el0，单独读 */
    str  x1, [sp, #248]         /* 存进 pt_regs.sp */
    ... ELR/SPSR 同 EL1 ...

/* RESTORE_EL0（返回 EL0）比 RESTORE_EL1 多两步：写回 sp_el0 再 eret */
RESTORE_EL0:
    ... ldp x0-x30, ELR, SPSR ...
    ldr  x1, [sp, #248]
    msr  sp_el0, x1             /* 恢复用户栈指针，用户栈不丢 */
    add  sp, sp, #272
    eret                         /* 按 SPSR.M=0(EL0t) 回到 EL0 */
```
这样 EL0 程序陷入内核再返回后，其用户栈指针完好无损。`ret_from_fork` 复用 `RESTORE_EL0`：首次切入用户线程时 `sp` 已指向预置的 `pt_regs`，恢复即 `eret` 进 EL0。

---

## 3. 系统调用分发

```c
void handle_syscall(pt_regs *r){
  ec=(esr>>26)&0x3F; if(ec!=0x15) return;
  switch(r->x[8]){
    case 64: /* write */ for(i< r->x[2]) uart_putchar(((char*)r->x[1])[i]); r->x[0]=len; break;
    case 172: r->x[0]=current->tid; break;
    case 93: thread_exit();
  }
}
```
用户侧 `register x8 asm("x8")` + `svc #0`。

### 3.1 线程退出栈回收（UAF 修复）

`thread_exit` 不再在运行中的栈上 `free_page`。它把 `kstack`（及用户线程的 `ustack`）压入全局 `zombie_stacks` 队列后 `irq_disable()` 并 `schedule()` 切走；切到的下一位线程在 `schedule` 返回点或 `thread_start` 首行调用 `reap_zombie_stack()` 统一回收。`thread_create_user` 若双栈任一分配失败，会释放已分配页再返回 -1。

---

## 4. 编译与运行（.bin）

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
aarch64-elf-gcc -c syscall.c -o syscall.o -g -std=gnu99 -ffreestanding -O0 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -c kernel.c -o kernel.o -g -std=gnu99 -ffreestanding -O0 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -g -T linker.ld -o kernel.elf -ffreestanding -nostdlib boot.o vectors.o sched.o uart.o kprintf.o dtb.o mm.o heap.o gic.o timer.o irq.o proc.o syscall.o kernel.o -lgcc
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
aarch64-elf-gcc -c syscall.c -o syscall.o -g -std=gnu99 -ffreestanding -O0 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -c kernel.c -o kernel.o -g -std=gnu99 -ffreestanding -O0 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -g -T linker.ld -o kernel.elf -ffreestanding -nostdlib boot.o vectors.o sched.o uart.o kprintf.o dtb.o mm.o heap.o gic.o timer.o irq.o proc.o syscall.o kernel.o -lgcc
aarch64-elf-objcopy -O binary kernel.elf kernel.bin
qemu-system-aarch64 -M virt -cpu cortex-a53 -nographic -kernel kernel.bin
```

实际 QEMU 输出（100ms 抢占，U1/U2 轮转，`getpid` 不同）：
```
Hello GeOS Phase 4!
mm: RAM [0x40000000 - 0x48000000] size=128 MB
mm: kernel_end=0x40299000 free_pages=32103
mmu: enabled (identity map RAM + UART)
heap: ready
threads created (EL1, via SVC)
syscall via SVC on, scheduler on
[U1 pid=1][U1 pid=1][U1 pid=1]...[U2 pid=2][U2 pid=2]...[U1 pid=1]...
```
`[U1]` 与 `[U2]` 交替，`pid` 不同证明 `getpid` 正确；`write` 经 `svc` 输出。

> 备注：为保持 2MB 块映射简洁，RAM 仍 EL1 可读写，故用户线程暂跑 EL1；EL0 真正隔离将在 Phase 5 改为 4KB 页表后完成。
