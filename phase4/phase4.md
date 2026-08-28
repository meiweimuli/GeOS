# GeOS Phase 4 详解：系统调用（SVC）

> 本阶段让线程通过 `svc #0` 陷入内核请求服务。
> 为保持简洁，RAM 暂保持 EL1 可读写（与 Phase 3 同），用户线程以内核线程形式演示 SVC 机制；真正的 EL0 隔离与独立页表将在 Phase 5 完成。

---

## 0. 文件

```
phase4/
├── syscall.h/c  系统调用分发（write/getpid/exit）
├── vectors.S    EL1 同步异常改为可返回（SVC 走 handle_syscall）
├── proc.h/c     沿用 Phase 3（本阶段暂用 thread_create，EL0 版本已备好）
├── mm.c         保持 EL1 映射（教学折中，EL0 隔离延后）
├── kernel.c     创建 U1/U2，演示 getpid + write
└── 其余同 phase3
```

---

## 1. SVC 机制（对应 x86 syscall）

- 用户：`x8=调用号, x0-x2=参数, svc #0, 结果在 x0`
- 硬件：`svc` 触发同步异常（ESR.EC=0x15），跳到 `VBAR_EL1+0x200`（EL1 同步）
- 内核：`vectors.S` 保存现场 → `handle_exception` 识别 EC=0x15 → 调 `handle_syscall` → 按 `x8` 分发 → 结果写回 `regs->x[0]` → `RESTORE+eret` 回用户

调用号沿用 Linux：64=write, 93=exit, 172=getpid。

---

## 2. 向量表改动（保持简洁）

原 `common_sync_el1` 为 `bl handle_exception; b .`（一去不返），现改为：

```asm
common_sync_el1: SAVE_EL1; bl handle_exception; RESTORE_EL1
```

`handle_exception` 对 SVC 返回（`handle_syscall` 已把 `x0` 填好），对其他异常仍 `while(1)`，`RESTORE` 不会被执行到。

---

## 3. 系统调用分发（`syscall.c`）

```c
void handle_syscall(pt_regs *r){
  ec=(esr>>26)&0x3F; if(ec!=0x15) return;
  switch(r->x[8]){
    case 64: // write
      for(i< r->x[2]) uart_putchar(((char*)r->x[1])[i]); r->x[0]=len; break;
    case 172: r->x[0]=current->tid; break;
    case 93: thread_exit();
  }
}
```

用户侧封装：

```c
long raw_syscall(n,a0,a1,a2){
  register long x8 asm("x8")=n, x0 asm("x0")=a0;
  asm("svc #0":"+r"(x0):"r"(x8),"r"(x1),"r"(x2));
  return x0;
}
```

---

## 4. 编译与运行（.bin）

```bash
aarch64-elf-as boot.S -o boot.o
aarch64-elf-as vectors.S -o vectors.o
aarch64-elf-as sched.S -o sched.o
for f in uart kprintf dtb mm heap gic timer irq proc syscall kernel; do
  aarch64-elf-gcc -c $f.c -o $f.o -std=gnu99 -ffreestanding -O2 -Wall -Wextra -mgeneral-regs-only
done
aarch64-elf-gcc -T linker.ld -o kernel.elf -ffreestanding -nostdlib boot.o vectors.o sched.o uart.o kprintf.o dtb.o mm.o heap.o gic.o timer.o irq.o proc.o syscall.o kernel.o -lgcc
aarch64-elf-objcopy -O binary kernel.elf kernel.bin
qemu-system-aarch64 -M virt -cpu cortex-a53 -nographic -kernel kernel.bin
```

预期（100ms 抢占，U1/U2 轮转，`getpid` 返回不同）：

```
threads created (EL1, via SVC)
syscall via SVC on, scheduler on
[U1 pid=1][U1 pid=1]...[U2 pid=2]...[U1 pid=1]...
```

`[U1]` 与 `[U2]` 交替出现，证明 `svc` 传参/返回与抢占调度均正常；`pid` 不同证明 `getpid` 正确。

> 备注：本阶段为保持 2MB 块映射的简洁，暂未将 RAM 设为 EL0 可读写，故用户线程仍跑在 EL1；EL0 真正隔离将在 Phase 5 改为 4KB 页表后完成。
