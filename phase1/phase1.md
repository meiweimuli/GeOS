# GeOS Phase 1 详解：内存管理（DTB / 页分配器 / MMU / 堆）

> 本阶段让内核从"能打印、能捕异常"升级为"知道自己有多少内存、能分配页、能开虚拟内存、能动态分配"。
> 对应《操作系统》里：物理内存发现 → 页帧管理（struct page）→ 页表与 __pa/__va → kmalloc。

---

## 0. 总览与文件拆分（满足"简洁可读、过大分开"）

```
phase1/
├── boot.S      启动 + 保存 DTB + 设栈 + 装向量表
├── vectors.S   16 入口异常向量表（同 Phase 0）
├── linker.ld   链接到 0x40080000，末尾提供 __bss_end
├── uart.h/c    PL011 串口驱动（独立模块）
├── kprintf.h/c 格式化输出（独立模块）
├── dtb.h/c     设备树最小解析（只取 /memory）
├── mm.h/c      物理页分配器 + MMU 页表（核心）
├── heap.h/c    内核堆 kmalloc/kfree（建立在页分配器之上）
├── kernel.c    主流程演示
└── phase1.md   本文
```

拆分后每个文件 < 150 行，职责单一，便于逐行阅读。

---

## 1. 为什么改用 .bin（裸二进制）

- **之前** `kernel.elf` 是 ELF 格式，QEMU 直接按 ELF 头加载到 `0x40000000`。
- **现在** `kernel.bin` 是 `objcopy -O binary` 剥掉 ELF 头后的扁平二进制，QEMU virt 的 `-kernel` 会把它当作 Linux Image 加载到 **`0x40080000`**（RAM 基址 + 512KB 偏移，这是 ARM64 Linux 的约定）。
- 因此 `linker.ld` 的基址必须同步改为 `0x40080000`，否则绝对地址（向量表、栈顶等）会错乱——我们已验证：改成 `0x40080000` 后再用 `-kernel kernel.bin`，异常向量仍能正确触发（PC 0x4008xxxx）。

> 额外收获：QEMU 会把 DTB 物理地址放进 **x0** 传入内核，这正好是 Linux 启动约定，也是本阶段要用的。

---

## 2. `boot.S` 的增量：保存 DTB

```asm
_start:
    mov  x20, x0          // 先把 DTB 地址（x0）存到 x20，x20 是被调用者保存寄存器，不会被后续覆盖
    mrs  x0, mpidr_el1     // 之后 x0 被复用做核心编号判断
    ...
el1_setup:
    ldr  x1, =stack_top
    mov  sp, x1
    ldr  x0, =exception_vectors
    msr  VBAR_EL1, x0
    isb
    mov  x0, x20           // 把 DTB 地址放回 x0，作为 kernel_main(dtb_paddr) 的第一个参数
    bl   kernel_main
```

- 按 AAPCS64，`kernel_main` 的第一个参数在 `x0`，所以 `mov x0,x20` 就是传参。
- `x20` 之所以安全，是因为 `boot.S` 全程只用 `x0-x3`，不会踩 `x20`。

---

## 3. `dtb.h/c` — 设备树：内存从哪来

ARM 没有"固定内存多大"的约定，内存大小与设备基址都写在 QEMU 传进来的**设备树（FDT）**里。

- 头部大端存储（`magic=0xd00dfeed`），需 `bswap32`。
- 结构块是一串 token：`BEGIN_NODE(1) / END_NODE(2) / PROP(3) / END(9)`。
- 我们只找节点名以 `memory` 开头、且属性名为 `reg` 的那一项；`reg` 里是 `[addr_hi, addr_lo, size_hi, size_lo]`（QEMU virt 用 2+2 单元格）。
- 大端转小端后组合成 64 位 `base/size`，返回给上层。

> 兜底：若解析失败（极少见），`kernel.c` 会用 QEMU virt 默认值 `base=0x40000000 size=128MB`。

---

## 4. `mm.h/c` — 两部分：页分配器 + MMU

### 4.1 物理页分配器（最简空闲链表）

把 `__bss_end`（链接脚本末尾，内核映像结束）向上对齐到 4KB 作为第一个空闲页，`[first_free, ram_end)` 逐页 4KB 加入链表：

```c
for (p = first_free; p+PAGE_SIZE <= ram_end; p+=PAGE_SIZE) {
    *(unsigned long*)p = free_list; // 每个空闲页前 8 字节存"下一个"
    free_list = p;
}
```

- `alloc_page()` 弹出头节点并清零；`free_page()` 推回头。
- `total_pages=32616`（128MB/4KB ≈ 32768，减去内核占用的页）。

这就是 chat 里 `struct page / mem_map / 伙伴系统` 的最简模型：先用链表讲清"页帧是分配单位"。

### 4.2 MMU 页表（2MB 块映射，identity 映射）

ARM64 4KB 粒度下：L0(512GB) → L1(1GB) → L2(2MB) → L3(4KB)。为简洁，我们只用 **L2 的 2MB 块描述符**，不建 L3。

- 静态 4KB 对齐的 4 张表：`pg_l0 / pg_l1 / pg_l2_dev / pg_l2_ram`。
- 链接：
  - `pg_l0[0] -> pg_l1`
  - `pg_l1[0] -> pg_l2_dev`（覆盖 0x00000000-0x3fffffff，串口 0x09000000 在此）
  - `pg_l1[1] -> pg_l2_ram`（覆盖 0x40000000-0x7fffffff，内核 RAM 在此）
- 填充：
  - `pg_l2_dev[72]`（0x09000000/2MB=72）填设备内存块（AttrIdx=1, Device nGnRnE）
  - `pg_l2_dev[64]`（0x08000000/2MB=64）把 GIC 一并映射，方便 Phase 2
  - `pg_l2_ram[0..63]` 把 0x40000000 起的 128MB 逐个 2MB 映射为普通内存（AttrIdx=0, WriteBack, Inner Shareable, AF=1）

关键寄存器（逐行含义见 `mm.c` 注释）：
- `MAIR_EL1 = 0x04FF`（Attr0=0xFF Normal, Attr1=0x04 Device）
- `TCR_EL1`：4KB 粒度，48 位虚拟地址，SH/Inner WB，IPS=40bit
- `TTBR0_EL1 / TTBR1_EL1 = pg_l0`，`TLBI VMALLE1` 刷新，`SCTLR_EL1.M/C/I=1` 开 MMU。

> 开 MMU 后 `kprintf` 仍能打印（`MMU test: ...`），证明串口与 RAM 的 identity 映射正确——这就是 chat 里"内核看到的仍是虚拟地址，只是高位权限打开"的实践。

**编译注意**：清空页表的 `for` 循环会被 GCC 向量化成 NEON 指令，而 EL1 默认未开启 FP/SIMD，会触发未定义异常。需加 `-mgeneral-regs-only` 禁止向量化（见下方编译指令）。

---

## 5. `heap.h/c` — 内核堆 kmalloc

在页分配器之上做"任意大小"分配：

- 每块头部 `struct block { size, next, free }`，`size` 含头部。
- `kmalloc` 首次适配：遍历找足够大的空闲块，过大则**分裂**；找不到则 `add_page()` 再申请一页（4KB）并入链表。
- `kfree` 标记空闲并尝试与下一个连续空闲块**合并**。
- 演示：先 `kmalloc(32)` 得 `a`，`kmalloc(100)` 得 `b`，释放 `a` 后再 `kmalloc(16)` 得到 `c` 复用了 `a` 的地址（`a=0x47ffe018 c=0x47ffe018`）。

---

## 6. 编译与运行（.bin 流程）

所有命令在 `phase1/` 内执行：

```bash
# 1) 汇编
aarch64-elf-as boot.S -o boot.o
aarch64-elf-as vectors.S -o vectors.o

# 2) 编译 C（-mgeneral-regs-only 避免 NEON 导致异常）
aarch64-elf-gcc -c uart.c    -o uart.o    -std=gnu99 -ffreestanding -O2 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -c kprintf.c -o kprintf.o -std=gnu99 -ffreestanding -O2 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -c dtb.c     -o dtb.o     -std=gnu99 -ffreestanding -O2 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -c mm.c      -o mm.o      -std=gnu99 -ffreestanding -O2 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -c heap.c    -o heap.o    -std=gnu99 -ffreestanding -O2 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -c kernel.c  -o kernel.o  -std=gnu99 -ffreestanding -O2 -Wall -Wextra -mgeneral-regs-only

# 3) 链接成 ELF（中间产物），再剥成扁平二进制
aarch64-elf-gcc -T linker.ld -o kernel.elf -ffreestanding -nostdlib boot.o vectors.o uart.o kprintf.o dtb.o mm.o heap.o kernel.o -lgcc
aarch64-elf-objcopy -O binary kernel.elf kernel.bin

# 4) 在 QEMU virt 上以裸二进制方式运行
qemu-system-aarch64 -M virt -cpu cortex-a53 -nographic -kernel kernel.bin
```

预期输出（节选）：
```
Hello GeOS Phase 1!
DTB paddr = 0x44000000
RAM from DTB: base=0x40000000 size=0x8000000 (128 MB)
mm: RAM [0x40000000 - 0x48000000] size=128 MB
mm: kernel_end=0x40098000 free_pages=32616
alloc p1=0x47fff000 p2=0x47ffe000
free p1
mmu: enabled (identity map RAM + UART)
MMU test: kprintf still works after enable
heap: ready
kmalloc a=0x47ffe018 b=0x47ffe050
a = ABCDEFGHIJ
Phase 1 done. System halt.
```

至此，GeOS 已拥有：从 DTB 发现内存 → 按页管理 → 虚拟内存（MMU identity 映射）→ 任意大小堆。这是 Phase 2（中断）与 Phase 3（进程）的地基。
