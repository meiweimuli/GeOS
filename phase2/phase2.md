# GeOS Phase 2 详解：中断（GIC / 定时器 / 异常分发）

> 本阶段让内核从"能开虚拟内存"升级为"能被异步中断打断"，并产生周期性心跳。
> 对应《操作系统》里：中断控制器、时钟中断、异常分发（sync vs IRQ）。

---

## 0. 与 phase1 的差异

| 维度 | phase1 | phase2（本阶段） | 原因 |
|------|--------|-------------------|------|
| 启动放行 | 无 `CNTHCTL` | `boot.S` `CNTHCTL_EL2=3` `CNTVOFF_EL2=0` | 放行 EL1 的 CNTV |
| 向量表 | 每入口完整宏（128B 内刚好） | 改为"表内 `mov x1,#slot; b 桩` + 表外 `SAVE/RESTORE` 桩"；槽位编号经栈回取保留 | 原宏超过 128B 覆盖下一入口 |
| 异常 vs 中断 | 仅 `handle_exception` | 新增 `handle_irq`，`common_sync` 停机 vs `common_irq` 可 `eret` 折返 | 区分同步/异步 |
| 中断控制器 | 无 | `gic.h/c` GICv2（`0x08000000/0x08010000` MMIO） | 总闸 |
| 定时器 | 无 | `timer.h/c` ARM Generic Timer 虚拟定时器 CNTV PPI 27 | 心跳 |
| CPU 开关 | 无 | `irq.h/c` `msr daifclr/set #2` + `pt_regs.h` 共享 | 使能 IRQ |
| FAR 诊断 | 无 | `handle_exception` 打印 `FAR_EL1` | 数据中止定位 |
| heap OOM 修复 | `add_page` 失败仍递归 | `add_page` 返回成功标志，`kmalloc` 失败返回 NULL | 物理页耗尽不爆栈 |

---

## 1. GICv2（简洁可读）

* QEMU `virt` 的 `GICD 0x08000000 / GICC 0x08010000` 全 MMIO，`GICD_CTLR=3, ISENABLER27|30, GICC_CTLR=1, PMR=0xFF` 即完成；GICv3 需大量 `ICC_*` 系统寄存器，不适合教学。
* Phase1 的 MMU 已把 `0x08000000` 的 2MB 块映射为 Device，可直接指针读写。

---

## 2. 虚拟定时器 CNTV

* 每核 `CNTFRQ_EL0=62.5MHz`，`tval = freq*ms/1000; msr cntv_tval_el0; msr cntv_ctl_el0,1`。
* 为何用 CNTV 而非 CNTP：QEMU EL1 下 CNTV（PPI 27）更可靠；`boot.S` 的 `drop_to_el1` 已设 `CNTHCTL_EL2=3, CNTVOFF_EL2=0` 放行两者，但文档与注释现已统一为"虚拟定时器 PPI 27"。

---

## 3. 向量表 b-to-common-stub

Phase1 的宏 `SAVE+bl+b.` 超 128 字节，IRQ 桩覆盖下一入口致 `ESR EC=0x00` 非法指令。修复为每入口仅 `mov x1,#slot; b common_*`（8 字节），真正大段 `SAVE/RESTORE` 在表外桩，桩内 `ldr x1,[sp,#8]` 回取槽位号，保证 `type 0..15` 不丢失。

---

## 4. Boot 放行计数器

`mov x1,#0x3; msr cnthctl_el2; msr cntvoff_el2,xzr`，否则 EL1 的 `mrs cntv_*` 会 trap 到 EL2。

---

## 5. 编译与运行（.bin）

### Windows (PowerShell / CMD)
```powershell
aarch64-elf-as boot.S -o boot.o
aarch64-elf-as vectors.S -o vectors.o
aarch64-elf-gcc -c uart.c -o uart.o -std=gnu99 -ffreestanding -O2 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -c kprintf.c -o kprintf.o -std=gnu99 -ffreestanding -O2 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -c dtb.c -o dtb.o -std=gnu99 -ffreestanding -O2 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -c mm.c -o mm.o -std=gnu99 -ffreestanding -O2 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -c heap.c -o heap.o -std=gnu99 -ffreestanding -O2 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -c gic.c -o gic.o -std=gnu99 -ffreestanding -O2 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -c timer.c -o timer.o -std=gnu99 -ffreestanding -O2 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -c irq.c -o irq.o -std=gnu99 -ffreestanding -O2 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -c kernel.c -o kernel.o -std=gnu99 -ffreestanding -O2 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -T linker.ld -o kernel.elf -ffreestanding -nostdlib boot.o vectors.o uart.o kprintf.o dtb.o mm.o heap.o gic.o timer.o irq.o kernel.o -lgcc
aarch64-elf-objcopy -O binary kernel.elf kernel.bin
qemu-system-aarch64 -M virt -cpu cortex-a53 -nographic -kernel kernel.bin
```

### macOS / Linux
```bash
aarch64-elf-as boot.S -o boot.o
aarch64-elf-as vectors.S -o vectors.o
aarch64-elf-gcc -c uart.c -o uart.o -std=gnu99 -ffreestanding -O2 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -c kprintf.c -o kprintf.o -std=gnu99 -ffreestanding -O2 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -c dtb.c -o dtb.o -std=gnu99 -ffreestanding -O2 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -c mm.c -o mm.o -std=gnu99 -ffreestanding -O2 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -c heap.c -o heap.o -std=gnu99 -ffreestanding -O2 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -c gic.c -o gic.o -std=gnu99 -ffreestanding -O2 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -c timer.c -o timer.o -std=gnu99 -ffreestanding -O2 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -c irq.c -o irq.o -std=gnu99 -ffreestanding -O2 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -c kernel.c -o kernel.o -std=gnu99 -ffreestanding -O2 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -T linker.ld -o kernel.elf -ffreestanding -nostdlib boot.o vectors.o uart.o kprintf.o dtb.o mm.o heap.o gic.o timer.o irq.o kernel.o -lgcc
aarch64-elf-objcopy -O binary kernel.elf kernel.bin
qemu-system-aarch64 -M virt -cpu cortex-a53 -nographic -kernel kernel.bin
```

实际 QEMU 输出（200ms 一次 Tick，`.` 为主循环进度）：
```
Hello GeOS Phase 2!
RAM base=0x40000000 size=128 MB
mmu & heap ready
GIC ready
IRQ enabled. Waiting for ticks...
....[Tick 1] ....[Tick 2] ....[Tick 3] ...
```
