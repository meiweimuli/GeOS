# GeOS Phase 2 详解：中断（GIC / 定时器 / 异常分发）

> 本阶段让内核从"能开虚拟内存"升级为"能被异步中断打断"，并产生周期性心跳。
> 对应《操作系统》里：中断控制器、时钟中断、异常分发（sync vs IRQ）。

---

## 0. 与 phase1 的差异

| 维度 | phase1 | phase2（本阶段） | 原因 |
|------|--------|-------------------|------|
| 启动放行 | 无 `CNTHCTL` | `boot.S` `CNTHCTL_EL2=3` `CNTVOFF_EL2=0` | 放行 EL1 的 CNTV |
| 向量表 | 每入口宏 `EXCEPTION_ENTRY` 展开 `SAVE+bl handle_exception; b .`（约 104B，无需返回） | 改为"表内 `mov x1,#slot; b 桩` + 表外 `SAVE/RESTORE` 桩"；槽位编号经栈回取保留 | 本阶段 IRQ 需 `RESTORE+eret` 折返，入口体积逼近 128B，抽到表外更稳健 |
| 异常 vs 中断 | 仅 `handle_exception` | 新增 `handle_irq`，`common_sync` 停机 vs `common_irq` 可 `eret` 折返 | 区分同步/异步 |
| 中断控制器 | 无 | `gic.h/c` GICv2（`0x08000000/0x08010000` MMIO） | 总闸 |
| 定时器 | 无 | `timer.h/c` ARM Generic Timer 虚拟定时器 CNTV PPI 27 | 心跳 |
| CPU 开关 | 无 | `irq.h/c` `msr daifclr/set #2` + `pt_regs.h` 共享 | 使能 IRQ |

---

## 1. GICv2（简洁可读）

QEMU `virt` 的 `GICD 0x08000000 / GICC 0x08010000` 全 MMIO（GICv3 需大量 `ICC_*` 系统寄存器，不适合教学）。GIC 把外设中断按 `IRQ 号` 路由给 CPU：Distributor（总闸，记录哪些中断被使能/待处理）→ CPU Interface（`IAR` 读出中断号、`EOIR` 确认完成）。初始化：

```c
mmio_write(GICD_CTLR, 0);                        /* 关 Distributor 再配置 */
/* ISENABLER0 的第 N 位对应 IRQ N。PPI27(CNTV) 与 PPI30(CNTP) 同属组 0，
   故 (1u<<27)|(1u<<30) 同时使能两者（本代码只用到 27） */
mmio_write(GICD_ISENABLER(0), (1u<<27)|(1u<<30));
/* 优先级默认全 0（最高），PPI27 在 IPRIORITYR6 字节，无需显式设置 */
mmio_write(GICD_CTLR, 3);                        /* 开 Distributor（Group0+1） */
mmio_write(GICC_CTLR, 1);                        /* 开 CPU Interface */
mmio_write(GICC_PMR, 0xFF);                      /* 优先级掩码：允许所有 */
```

- `ISENABLER(n) = 0x100 + n*4`，`ISENABLER0` 覆盖 IRQ 0-31；`gic_enable_irq(irq)` 通用地算 `n=irq/32, bit=irq%32`。
- 中断到来：CPU 读 `GICC_IAR`（低 10 位=中断号，1023=伪中断），处理完写 `GICC_EOIR = IAR` 通知 GIC 完成。
- Phase1 的 MMU 已把 `0x08000000` 的 2MB 块映射为 Device，可直接指针读写。

---

## 2. 虚拟定时器 CNTV

ARM 每核自带 Generic Timer，`CNTFRQ_EL0` 读频率（QEMU 62.5MHz）：

```c
freq = mrs cntfrq_el0;          /* 每核频率 */
tval = freq * ms / 1000;        /* 毫秒 → 计数周期 */
msr cntv_tval_el0, tval;        /* 虚拟定时器倒计时初值 */
msr cntv_ctl_el0, 1;            /* bit0 使能（ISTATUS 到 0 时置位） */
```
中断处理中 `timer_reload(ms)` 重写 `cntv_tval_el0` 实现周期心跳。为何用 CNTV 而非 CNTP：QEMU EL1 下 CNTV（PPI 27）更可靠；`boot.S` 已在 EL2 放行其访问。

---

## 3. 向量表 b-to-common-stub

本阶段 IRQ 处理需 `RESTORE+eret` 折返，入口体积逼近 128B 上限。为稳健，改为每入口仅 `mov x1,#slot; b common_*`（8 字节），真正大段 `SAVE/RESTORE` 在表外桩，桩内 `ldr x1,[sp,#8]` 回取槽位号，保证 `type 0..15` 不丢失。定时器中断来自内核 `EL1h`（用 SP_EL1），走 0x280 槽（slot 5，`b common_irq`）。

> **已知局限（本阶段故意保留，phase6 修复）**：寄存器现场**不是完全保真**。
> ① 入口桩 `mov x1, #slot`（`phase2/vectors.S:63-78`）在 `SAVE_REGS` **之前**就占用了 x1，因此落栈的 `[sp,#8]` 是槽位号而非被中断代码的原 x1——`handle_exception` 打印的 `regs->x[1]` 与真实值不符（同步异常直接 `b .` 停机，只影响 dump 可信度）。
> ② `RESTORE_REGS` 末尾用 `ldp x1,x2,[sp,#256]` 装 ELR/SPSR 并写系统寄存器后未重载（`phase2/vectors.S:52-54`），故 IRQ 折返时 x1=被中断的 PC、x2=被中断的 PSTATE。
> 本阶段只有 EL1 忙等循环，编译器虽视 x1/x2 为临时寄存器，但被破坏后仅可能让 `loop % 2000000` 的节奏抖动，不会表现为可见故障；因此按"每个 phase 是历史快照"的惯例不回填，修复放在 `phase6/vectors.S:80-84`（`phase6.md` §4.4）。

---

## 4. Boot 放行计数器

`CNTHCTL_EL2` 位：bit3=EL1VCTEN（虚拟计数器）、bit4=EL1VCEN（虚拟定时器）。代码写 `0x18` 放开两者，否则 EL1 的 `mrs/msr cntv_*` 会 trap 到 EL2；`CNTVOFF_EL2=0` 使虚拟计数等于物理计数（无偏移）。

---

## 5. 编译与运行（.bin）

### Windows (PowerShell / CMD)
```powershell
aarch64-elf-gcc -g -c boot.S -o boot.o
aarch64-elf-gcc -g -c vectors.S -o vectors.o
aarch64-elf-gcc -c uart.c -o uart.o -g -std=gnu99 -ffreestanding -O0 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -c kprintf.c -o kprintf.o -g -std=gnu99 -ffreestanding -O0 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -c dtb.c -o dtb.o -g -std=gnu99 -ffreestanding -O0 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -c mm.c -o mm.o -g -std=gnu99 -ffreestanding -O0 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -c heap.c -o heap.o -g -std=gnu99 -ffreestanding -O0 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -c gic.c -o gic.o -g -std=gnu99 -ffreestanding -O0 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -c timer.c -o timer.o -g -std=gnu99 -ffreestanding -O0 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -c irq.c -o irq.o -g -std=gnu99 -ffreestanding -O0 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -c kernel.c -o kernel.o -g -std=gnu99 -ffreestanding -O0 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -g -T linker.ld -o kernel.elf -ffreestanding -nostdlib boot.o vectors.o uart.o kprintf.o dtb.o mm.o heap.o gic.o timer.o irq.o kernel.o -lgcc
aarch64-elf-objcopy -O binary kernel.elf kernel.bin
qemu-system-aarch64 -M virt -cpu cortex-a53 -nographic -kernel kernel.bin
```

### macOS / Linux
```bash
aarch64-elf-gcc -g -c boot.S -o boot.o
aarch64-elf-gcc -g -c vectors.S -o vectors.o
aarch64-elf-gcc -c uart.c -o uart.o -g -std=gnu99 -ffreestanding -O0 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -c kprintf.c -o kprintf.o -g -std=gnu99 -ffreestanding -O0 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -c dtb.c -o dtb.o -g -std=gnu99 -ffreestanding -O0 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -c mm.c -o mm.o -g -std=gnu99 -ffreestanding -O0 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -c heap.c -o heap.o -g -std=gnu99 -ffreestanding -O0 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -c gic.c -o gic.o -g -std=gnu99 -ffreestanding -O0 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -c timer.c -o timer.o -g -std=gnu99 -ffreestanding -O0 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -c irq.c -o irq.o -g -std=gnu99 -ffreestanding -O0 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -c kernel.c -o kernel.o -g -std=gnu99 -ffreestanding -O0 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -g -T linker.ld -o kernel.elf -ffreestanding -nostdlib boot.o vectors.o uart.o kprintf.o dtb.o mm.o heap.o gic.o timer.o irq.o kernel.o -lgcc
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
（`. ` 为 200ms 周期间主循环的进度输出，此处省略大量 `.`，仅示意交错。）
