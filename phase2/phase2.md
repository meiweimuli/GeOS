# GeOS Phase 2 详解：中断（GIC / 定时器 / 异常分发）

> 本阶段让内核从"能开虚拟内存"升级为"能被异步中断打断"，并产生周期性心跳。
> 对应《操作系统》里：中断控制器、时钟中断、异常分发（sync vs IRQ）。

---

## 0. 总览与文件

```
phase2/
├── boot.S      启动（新增：CNTHCTL_EL2 允许 EL1 访问计数器）
├── vectors.S   2KB 对齐向量表（改为"表内 b 跳转 + 表外通用桩"）
├── linker.ld   同 Phase 1（0x40080000，.bin）
├── uart/kprintf/dtb/mm/heap  沿用 Phase 1
├── gic.h/c     GICv2 驱动（Distributor/CPU Interface）
├── timer.h/c   ARM 通用定时器 CNTV（虚拟定时器，PPI 27）
├── irq.h/c     CPU 中断开关（DAIF）与分发
├── pt_regs.h   异常现场结构（供 vectors 与 C 共享）
├── kernel.c    演示：GIC+Timer → 500ms Tick
└── phase2.md   本文
```

---

## 1. 为什么选 GICv2（简洁可读）

- QEMU `virt` 支持 GICv2 与 GICv3，但 **GICv2 全是 MMIO**（读写 `0x08000000`/`0x08010000`），初始化不到 50 行；GICv3 需要操作大量系统寄存器（`ICC_*_EL1`）与亲和力路由，教学不友好。
- Phase 1 的 MMU 已把 `0x08000000` 的 2MB 块映射为 Device 内存，所以直接用指针读写 GIC 寄存器即可，无需额外映射。

---

## 2. `gic.c` — 中断控制器的"总闸"

- **基址**：Distributor `0x08000000`，CPU Interface `0x08010000`（QEMU virt 固定）。
- **关键寄存器**：
  - `GICD_CTLR`：`3` 同时使能 Group0/Group1（兼容 QEMU 安全状态）。
  - `GICD_ISENABLER0`：使能 PPI 27（CNTV）与 30（CNTP），`1<<27 | 1<<30`。
  - `GICC_CTLR=1`、`GICC_PMR=0xFF`：CPU 接口使能且允许所有优先级。

> 教学点：外设的 IRQ 先到 GIC，GIC 再择机送给某个 CPU；CPU 读 `GICC_IAR` 得知是谁，写 `GICC_EOIR` 表示处理完成。

---

## 3. `timer.c` — 通用定时器的"心跳"

ARM 每核自带 Generic Timer，QEMU 的频率 `CNTFRQ_EL0 = 62.5MHz`。

- **为何用 CNTV 而非 CNTP**：在 QEMU EL1 下，CNTV（虚拟定时器，PPI 27）更可靠；CNTP（物理定时器，PPI 30）需 EL2 的 `CNTHCTL_EL2` 放行。我们在 `boot.S` 的 `drop_to_el1` 中已设 `CNTHCTL_EL2=3` 与 `CNTVOFF_EL2=0`，两者均可，但 CNTV 在 QEMU 文档中更常用，故选用 CNTV。
- **三行配置**：
  ```c
  freq = mrs cntfrq_el0;
  tval = freq * ms / 1000;
  msr cntv_tval_el0, tval; // 倒计时
  msr cntv_ctl_el0, 1;     // 使能
  ```
- 中断处理中 `timer_reload(200)` 重新装载，实现 200ms 周期 Tick。

---

## 4. `vectors.S` — 从"一去不返"到"安全折返"

Phase 0 的宏把 `SAVE + bl + b .` 全塞进 128 字节入口，导致 **IRQ 桩超过 128 字节、覆盖下一入口**，CPU 跳到非法指令（ESR=0）。这是本阶段踩到的真坑。

**修复**：向量表内每入口仅一条 `b` 指令，真正的大段 `SAVE/RESTORE` 放在表外的两个通用桩：

```asm
.balign 0x800
exception_vectors:
    .balign 0x80; b common_sync // sync
    .balign 0x80; b common_irq  // IRQ  ← 定时器走这里
    ...

common_sync: SAVE; mov x0,sp; bl handle_exception; b .
common_irq:  SAVE; mov x0,sp; bl handle_irq; RESTORE; eret
```

- `SAVE`：`sub sp,#272` 构造 `pt_regs`（与 `pt_regs.h` 一一对应），保存 ELR/SPSR。
- `RESTORE`：反向 `ldp/ldr`，`msr ELR_EL1/SPSR_EL1`，`add sp,#272; eret` 回到被打断处。

---

## 5. `irq.h/c` 与 CPU 级开关

- `irq_enable() { msr daifclr,#2 }` 清除 `DAIF.I`（IRQ 屏蔽位），`irq_disable()` 置位。
- `handle_irq(regs,type)`：读 `GICC_IAR & 0x3FF` 得 `irq_id`，若为 27/30 则 `tick++` 并 `timer_reload`，最后写 `GICC_EOIR = iar` 通知完成。

---

## 6. `boot.S` 的增量：放行计数器

在 `drop_to_el1` 中：

```asm
mov x1,#0x3; msr cnthctl_el2,x1 // EL1 可访问 CNTP/CNTV
msr cntvoff_el2,xzr             // 虚拟偏移清零
```

若 QEMU 直接以 EL1 启动，此段不执行也不影响；若以 EL2 启动，则 EL1 的 `mrs cntv_ctl_el0` 不会 trap。

---

## 7. 编译与运行（.bin）

```bash
aarch64-elf-as boot.S -o boot.o
aarch64-elf-as vectors.S -o vectors.o
for f in uart kprintf dtb mm heap gic timer irq kernel; do
  aarch64-elf-gcc -c $f.c -o $f.o -std=gnu99 -ffreestanding -O2 -Wall -Wextra -mgeneral-regs-only
done
aarch64-elf-gcc -T linker.ld -o kernel.elf -ffreestanding -nostdlib boot.o vectors.o uart.o kprintf.o dtb.o mm.o heap.o gic.o timer.o irq.o kernel.o -lgcc
aarch64-elf-objcopy -O binary kernel.elf kernel.bin
qemu-system-aarch64 -M virt -cpu cortex-a53 -nographic -kernel kernel.bin
```

预期（200ms 一次 Tick，`.` 是主循环进度）：

```
Hello GeOS Phase 2!
RAM base=0x40000000 size=128 MB
mmu & heap ready
GIC ready
IRQ enabled. Waiting for ticks...
....[Tick 1] ....[Tick 2] ....[Tick 3] ...
```

至此，GeOS 拥有异步中断能力与心跳，为 Phase 3 的抢占式调度打下硬件基础。
