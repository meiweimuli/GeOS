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
| 栈回收 UAF 修复 | `thread_exit` 释放运行中的栈 | 继承 phase3：`zombie_stacks` 队列 + `reap_zombie_stack` 由下一位切换者回收（kstack+ustack） | 避免 use-after-free |
| 调度重入保护 | `schedule` 无关中断 | `thread_exit`/`thread_yield` 用 `irq_disable`/`irq_enable` 包裹 | 防 IRQ 重入 |
| 分配失败回滚 | 无 | `thread_create_user` 双栈任一失败即释放已分配页 | 防泄漏 |

---

## 1. SVC 机制（对应 x86 syscall）

* 用户：`x8=调用号, x0-x2=参数, svc #0, 结果在 x0`
* 硬件：`svc` 触发同步异常（`ESR.EC=0x15`），跳到 `VBAR_EL1+0x200`（EL1 同步）或 `0x400`（EL0 同步）
* 内核：`vectors.S` 保存现场 → `handle_exception` 识别 `EC=0x15` → 调 `handle_syscall` → 按 `x8` 分发 → 结果写回 `regs->x[0]` → `RESTORE+eret` 回用户

调用号沿用 Linux：64=write, 93=exit, 172=getpid。

---

## 2. 向量表改动

原 `common_sync` 为 `bl handle_exception; b .`，现 `common_sync_el1` 为 `SAVE_EL1; bl handle_exception; RESTORE_EL1`，对 SVC 返回，对其他异常 `while(1)`；新增 `EL0` 入口 `0x400 sync_el0 → SAVE_EL0; bl handle_syscall; RESTORE_EL0`。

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

---

## 4. 编译与运行（.bin）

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
aarch64-elf-gcc -c syscall.c -o syscall.o -std=gnu99 -ffreestanding -O2 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -c kernel.c -o kernel.o -std=gnu99 -ffreestanding -O2 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -T linker.ld -o kernel.elf -ffreestanding -nostdlib boot.o vectors.o sched.o uart.o kprintf.o dtb.o mm.o heap.o gic.o timer.o irq.o proc.o syscall.o kernel.o -lgcc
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
aarch64-elf-gcc -c syscall.c -o syscall.o -std=gnu99 -ffreestanding -O2 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -c kernel.c -o kernel.o -std=gnu99 -ffreestanding -O2 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -T linker.ld -o kernel.elf -ffreestanding -nostdlib boot.o vectors.o sched.o uart.o kprintf.o dtb.o mm.o heap.o gic.o timer.o irq.o proc.o syscall.o kernel.o -lgcc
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
