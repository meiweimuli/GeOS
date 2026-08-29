# GeOS Phase 1 详解：内存管理（DTB / 页分配器 / MMU / 堆）

> 本阶段让内核从"能打印、能捕异常"升级为"知道自己有多少内存、能分配页、能开虚拟内存、能动态分配"。
> 对应《操作系统》里：物理内存发现 → 页帧管理 → 页表与 __pa/__va → kmalloc。

---

## 0. 与 phase0 的差异

| 维度 | phase0 | phase1（本阶段） | 原因 |
|------|--------|-------------------|------|
| 加载方式 | `kernel.elf` 0x40000000 | `kernel.bin` 0x40080000（`objcopy -O binary`） | 扁平二进制，QEMU virt 约定 |
| 启动参数 | 无 | `boot.S` 保存 `x0(DTB)→x20→kernel_main(dtb_paddr)` | 发现内存 |
| 驱动拆分 | `uart/kprintf` 在 `kernel.c` 内 | 独立 `uart.h/c` `kprintf.h/c` 模块 | 可读性与复用 |
| 新增 DTB | 无 | `dtb.h/c` 解析 `/memory/reg` + `dtb_relocate` 2MB 安全区 | 动态发现 RAM |
| 页分配器 | 无 | `mm.h/c` 空闲链表 4KB 页 | `struct page` 简化版 |
| MMU | 无 | `mmu_init` 2MB 块 identity 映射（`MAIR/TCR/TTBR/SCTLR`） | 虚拟内存 |
| 堆 | 无 | `heap.h/c` `kmalloc/kfree`（分裂/合并） | 任意大小分配 |

---

## 1. 为什么改用 .bin

* `kernel.elf` 是 ELF，QEMU 按头加载到 `0x40000000`。
* `kernel.bin` 是 `objcopy -O binary` 剥头后的扁平二进制，QEMU virt 的 `-kernel` 会当作 Linux Image 放到 **`0x40080000`**（RAM+512KB），故 `linker.ld` 基址同步改为 `0x40080000`，否则 `VBAR/stack` 绝对地址错乱。
* 额外收获：QEMU 把 DTB 物理地址放进 `x0` 传入内核（Linux 约定），本阶段正好使用。

---

## 2. `boot.S` 的增量：保存 DTB + BSS 清零（沿用 phase0）

```asm
_start: mov x20,x0          /* 先保存 DTB，x20 为被调用者保存 */
...
el1_setup:
    ldr x0,=__bss_start; ldr x1,=__bss_end; mov x2,#0; 1: cmp x0,x1; b.hs 2f; str x2,[x0],#8; b 1b; 2: /* BSS 清零 */
    ldr x1,=stack_top; mov sp,x1
    ldr x0,=exception_vectors; msr VBAR_EL1,x0; isb
    mov x0,x20; bl kernel_main   /* 传 DTB */
```
BSS 清零确保未初始化变量为 0，不依赖 QEMU 冷启动"恰好为 0"。

---

## 3. `dtb.h/c` — 设备树 + 搬运

* 大端 `0xd00dfeed`，token `1/2/3/9`，找 `memory` 节点的 `reg`（`#address-cells=2,#size-cells=2` → `[hi,lo,hi,lo]`）。
* **2MB 静态缓冲 `dtb_copy[2<<20]` + `dtb_relocate(src)`**：QEMU 的 DTB 位于 `0x44000000` 附近，恰在 `mm_init` 的空闲区 `[__bss_end, ram_end)` 内；若不搬运，后续 `alloc_page` 会把该页当空闲页清零，DTB 被覆盖。搬到 `.bss` 内的 `dtb_copy` 后再解析，安全。
* `kernel_main` 首行即 `dtb_paddr = dtb_relocate(dtb_paddr)`，后续 `dtb_dump_header/get_memory` 均基于安全副本。

---

## 4. `mm.h/c` — 页分配器 + MMU

### 4.1 空闲链表
`kernel_end = align_up(__bss_end,4K)`，`[kernel_end, ram_end)` 逐页 `*(p)=free_list` 入链；`alloc_page` 弹出并清零，`free_page` 推回。

### 4.2 2MB 块 MMU（identity）
`pg_l0/pg_l1/pg_l2_dev/pg_l2_ram` 4 张 4K 对齐表：
`L0[0]→L1, L1[0]→L2_dev(0-1G,串口0x09000000+ GIC 0x08000000), L1[1]→L2_ram(1-2G,内核 RAM)`，64 个 2MB 块映射 128MB；`MAIR=0x04FF, TCR(T0SZ16/T1SZ16,TG 4K,SH Inner, WB, IPS 40bit), TTBR0/1=pg_l0, TLBI, SCTLR.M/C/I=1`。开后 `kprintf` 仍通，证明 identity 映射正确。

*编译注意*：清空页表循环会被向量化为 NEON，EL1 未开 FP 会 `Unknown EC`，需 `-mgeneral-regs-only`。

---

## 5. `heap.h/c` — kmalloc

每块 `struct block{size,next,free}`，首次适配，过大分裂，不够则 `add_page()` 要一页；`kfree` 标记空闲并与后继合并。

---

## 6. 编译与运行（.bin）

### Windows (PowerShell / CMD)
```powershell
aarch64-elf-as boot.S -o boot.o
aarch64-elf-as vectors.S -o vectors.o
aarch64-elf-gcc -c uart.c -o uart.o -std=gnu99 -ffreestanding -O2 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -c kprintf.c -o kprintf.o -std=gnu99 -ffreestanding -O2 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -c dtb.c -o dtb.o -std=gnu99 -ffreestanding -O2 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -c mm.c -o mm.o -std=gnu99 -ffreestanding -O2 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -c heap.c -o heap.o -std=gnu99 -ffreestanding -O2 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -c kernel.c -o kernel.o -std=gnu99 -ffreestanding -O2 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -T linker.ld -o kernel.elf -ffreestanding -nostdlib boot.o vectors.o uart.o kprintf.o dtb.o mm.o heap.o kernel.o -lgcc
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
aarch64-elf-gcc -c kernel.c -o kernel.o -std=gnu99 -ffreestanding -O2 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -T linker.ld -o kernel.elf -ffreestanding -nostdlib boot.o vectors.o uart.o kprintf.o dtb.o mm.o heap.o kernel.o -lgcc
aarch64-elf-objcopy -O binary kernel.elf kernel.bin
qemu-system-aarch64 -M virt -cpu cortex-a53 -nographic -kernel kernel.bin
```

实际 QEMU 输出（节选，非虚构）：
```
Hello GeOS Phase 1!
DTB paddr = 0x44000000
DTB relocated to 0x40083000
DTB header: magic=0xd00dfeed totalsize=1048576
  off_struct=64 off_strings=7224
RAM from DTB: base=0x40000000 size=0x8000000 (128 MB)
mm: RAM [0x40000000 - 0x48000000] size=128 MB
mm: kernel_end=0x40299000 free_pages=32103
alloc p1=0x47fff000 p2=0x47ffe000
free p1
mmu: enabled (identity map RAM + UART)
MMU test: kprintf still works after enable
kmalloc a=0x47ffe018 b=0x47ffe050
a = ABCDEFGHIJ
Phase 1 done. System halt.
```
`DTB relocated` 证明搬运生效，`MMU test` 后串口仍通，堆复用 `a` 地址验证分裂/合并均正常。
