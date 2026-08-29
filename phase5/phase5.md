# GeOS Phase 5 详解：进程模型（fork / exec / wait）

> 本阶段实现真正的虚拟地址隔离与进程生命周期。
> 对应《操作系统》里：地址空间、页表复制、ELF 加载、孤儿收养。

---

## 0. 与 phase4 的差异

| 维度 | phase4 | phase5（本阶段） | 原因 |
|------|--------|-------------------|------|
| MMU | 2MB 块 identity EL1 | 保留 2MB 块内核（L1[1] EL1），新增 4KB 页用户空间（L1[0]→L2→L3 EL0，`map_page` 按需建表） | 隔离 |
| 页表管理 | 无 | `mm.h/c` `create_user_pgdir`（复制高半、私有低半）、`map_page`、`free_user_pgdir`（含 L3 数据页回收） | 每进程地址空间 |
| ELF 加载 | 无 | `elf.h/c` 极简 ELF64（PT_LOAD，`p_memsz` 清零，扁平回退） | 加载器 |
| 进程控制 | `kstack/ustack` 双栈 | 扩展 `pg_dir/parent_tid/exit_code` + `fork/exec/wait/exit` + `ret_from_fork` | 生命周期 |
| 系统调用 | `write/getpid/exit` | 新增 `fork(220)/exec(221)/wait(260)`（号沿用 clone/exec/wait4，教学取名 fork/exec） | 进程原语 |
| 用户程序 | 无 | `user_exec.S`（`mov x8,64 write; mov x8,93 exit`）→ `user_elf.h/c` 53B 扁平（ELF 回退亦测） | exec 目标 |
| 调度 | 仅 `ttbr0` 固定 | `schedule` 切 `ttbr0_el1` + `tlbi` | 地址空间切换 |
| exec 栈保留修复 | 无 | `sys_exec` 仅释放旧代码页 `0x400000`，保留/重映射用户栈 `0x410000` | 新程序压栈不 fault |
| 分配失败回滚 | 无 | `thread_create_user`/`sys_fork` 任一 `alloc_page` 失败即回滚已分配页 | 防泄漏 |
| 调度重入保护 | `schedule` 无关中断 | 继承 phase4：`thread_exit` 用 `irq_disable` 包裹 | 防 IRQ 重入 |

> 注：`220/221/260` 为 Linux `clone/execve/wait4` 号，文档以 `fork/exec/wait` 称之属教学简化。

---

## 1. 地址隔离（4KB 动态建表）

* 内核 RAM（`0x40080000`）仍 2MB 块（`L1[1]→L2_ram` EL1）保持简洁。
* 用户 `0x400000` 代码、`0x410000` 栈 各 4KB 页（`L1[0]→L2→L3` EL0），`map_page` 自动分配 L3，`create_user_pgdir` 私有低半、共享高半。
* 切换：`msr ttbr0_el1, next->pg_dir; isb; tlbi vmalle1; dsb sy; isb`。

---

## 2. ELF 加载器

* 验 `0x7f ELF`，遍历 `e_phoff` 的 `PT_LOAD`，按 `p_vaddr/p_memsz` 分配页、`map_page(EL0)`、复制 `p_filesz`，余 `filesz→memsz` 保持零（`alloc_page` 已清零）。
* 扁平回退：非 ELF 直接 `map_page 0x400000`。

---

## 3. fork / exec / wait

* **fork**：寻 `FREE` 槽，`kstack+pgdir`，复制父两页（`0x400000/0x410000`）内容，复制 `pt_regs` 置 `x0=0`，`pc=ret_from_fork`，`ustack` 由页表统一回收。
* **exec**：遍历 `0x400000` 所在 L3 全释旧页，`elf_load` 或扁平映射，重置 `regs->pc=entry, regs->sp=0x410000+4096`，`tlbi` 后 `eret`。
* **exit/wait**：`exit` 置 `ZOMBIE` 并收养孤儿到 PID 1；`wait` 轮询收割 `ZOMBIE`，`free_user_pgdir`（含数据页）+ `kstack`，返回 tid。

---

## 4. 编译与运行（.bin）

### Windows (PowerShell / CMD)
```powershell
aarch64-elf-as user_exec.S -o user_exec.o
aarch64-elf-ld -Ttext 0x400000 user_exec.o -o user_exec.elf
aarch64-elf-objcopy -O binary user_exec.elf user_exec.bin
python -c "import pathlib; d=pathlib.Path('user_exec.bin').read_bytes(); open('user_elf.h','w').write('extern unsigned char user2_elf[];\nextern unsigned int user2_elf_len;\n'); open('user_elf.c','w').write('unsigned char user2_elf[] = {'+','.join(hex(b) for b in d)+'};\nunsigned int user2_elf_len = '+str(len(d))+';\n')"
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
aarch64-elf-gcc -c elf.c -o elf.o -std=gnu99 -ffreestanding -O2 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -c user_elf.c -o user_elf.o -std=gnu99 -ffreestanding -O2 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -c kernel.c -o kernel.o -std=gnu99 -ffreestanding -O2 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -T linker.ld -o kernel.elf -ffreestanding -nostdlib boot.o vectors.o sched.o uart.o kprintf.o dtb.o mm.o heap.o gic.o timer.o irq.o proc.o syscall.o elf.o user_elf.o kernel.o -lgcc
aarch64-elf-objcopy -O binary kernel.elf kernel.bin
qemu-system-aarch64 -M virt -cpu cortex-a53 -nographic -kernel kernel.bin
```

### macOS / Linux
```bash
aarch64-elf-as user_exec.S -o user_exec.o
aarch64-elf-ld -Ttext 0x400000 user_exec.o -o user_exec.elf
aarch64-elf-objcopy -O binary user_exec.elf user_exec.bin
python3 -c "import pathlib; d=pathlib.Path('user_exec.bin').read_bytes(); open('user_elf.h','w').write('extern unsigned char user2_elf[];\nextern unsigned int user2_elf_len;\n'); open('user_elf.c','w').write('unsigned char user2_elf[] = {'+','.join(hex(b) for b in d)+'};\nunsigned int user2_elf_len = '+str(len(d))+';\n')"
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
aarch64-elf-gcc -c elf.c -o elf.o -std=gnu99 -ffreestanding -O2 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -c user_elf.c -o user_elf.o -std=gnu99 -ffreestanding -O2 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -c kernel.c -o kernel.o -std=gnu99 -ffreestanding -O2 -Wall -Wextra -mgeneral-regs-only
aarch64-elf-gcc -T linker.ld -o kernel.elf -ffreestanding -nostdlib boot.o vectors.o sched.o uart.o kprintf.o dtb.o mm.o heap.o gic.o timer.o irq.o proc.o syscall.o elf.o user_elf.o kernel.o -lgcc
aarch64-elf-objcopy -O binary kernel.elf kernel.bin
qemu-system-aarch64 -M virt -cpu cortex-a53 -nographic -kernel kernel.bin
```

实际 QEMU 输出（非占位）：
```
Hello GeOS Phase 5!
mm: RAM [0x40000000 - 0x48000000] size=128 MB
mm: kernel_end=0x4029a000 free_pages=32102
mmu: enabled (identity map RAM + UART)
heap: ready
init user created
fork/exec/wait ready
[Init] Hello, PID 1
[Child] before exec
Hello from exec!
[Init] reaped child
[Init] Active
[Init] Active
...
```
`[Init]/[Child]` 验证 fork 复制，`Hello from exec!` 验证夺舍，`reaped` 验证 wait 回收与页表释放。
