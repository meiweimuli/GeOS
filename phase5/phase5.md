# GeOS Phase 5 详解：进程模型（fork / exec / wait）

> 本阶段实现真正的虚拟地址隔离与进程生命周期。
> 对应《操作系统》里：地址空间、页表复制、ELF 加载、写时复制思想简化版、孤儿收养。

---

## 0. 文件

```
phase5/
├── mm.h/c      新增 create_user_pgdir / map_page / free_user_pgdir
├── elf.h/c     极简 ELF64 加载器（PT_LOAD）
├── proc.h/c    进程控制块扩展（pg_dir/parent/exit）+ fork/exec/wait
├── syscall.h/c 新增 fork/exec/wait 分发
├── user_elf.h/c 嵌入的扁平用户程序（exec 目标，53 字节）
├── user_exec.S  生成该程序的源码（mov/write/exit）
├── kernel.c    Init 进程演示 fork→exec→wait
└── 其余同 phase4
```

---

## 1. 地址隔离（4KB 页动态建表）

- 内核 RAM（0x40080000）仍用 2MB 块（L1[1]→L2_ram，EL1 仅）保持简洁。
- 用户空间（0x400000、0x410000）用 4KB 页（L1[0]→L2→L3，EL0 可读写），按需分配 L3。
- `map_page(pgdir, vaddr, paddr, AP)` 自动建表，`create_user_pgdir` 复制内核高半、为低半新建私有 L2。
- 切换：`msr ttbr0_el1, next->pg_dir; tlbi vmalle1`。

---

## 2. ELF 加载器（30 行）

- 检查 `0x7f ELF`，遍历 `e_phoff` 的程序头，`PT_LOAD` 段按 `p_vaddr/p_memsz` 分配页、`map_page` 映射、复制 `p_filesz` 字节。
- 扁平二进制回退：若非 ELF，直接映射到 `0x400000`。

---

## 3. fork / exec / wait

- **fork**：找空闲槽，`alloc_page` 建 kstack/pg_dir，复制父进程 0x400000/0x410000 两页内容，复制 `pt_regs` 并置 `x0=0`，`pc=ret_from_fork`。
- **exec**：释放旧 0x400000 页，`elf_load` 新程序到当前 pg_dir，重置 `regs->pc=entry, regs->sp=0x410000+4096`，`tlbi` 后 `eret` 即运行新程序。
- **exit/wait**：`exit` 置 `ZOMBIE` 并收养孤儿到 PID 1；`wait` 轮询收割 `ZOMBIE` 子进程，回收 kstack/pg_dir。

---

## 4. 编译与运行（.bin）

```bash
# 生成 exec 目标（已含在 user_elf.h，仅需一次）
aarch64-elf-as user_exec.S -o user_exec.o
aarch64-elf-ld -Ttext 0x400000 user_exec.o -o user_exec.elf
aarch64-elf-objcopy -O binary user_exec.elf user_exec.bin
python3 -c "import pathlib; d=pathlib.Path('user_exec.bin').read_bytes(); open('user_elf.h','w').write(f'extern unsigned char user2_elf[];\\nextern unsigned int user2_elf_len;\\n'); open('user_elf.c','w').write(f'unsigned char user2_elf[] = {{{ \", \".join(hex(b) for b in d) }}};\\nunsigned int user2_elf_len = {len(d)};\\n')"

# 构建内核
aarch64-elf-as boot.S -o boot.o; aarch64-elf-as vectors.S -o vectors.o; aarch64-elf-as sched.S -o sched.o
for f in uart kprintf dtb mm heap gic timer irq proc syscall elf user_elf kernel; do
  aarch64-elf-gcc -c $f.c -o $f.o -std=gnu99 -ffreestanding -O2 -Wall -Wextra -mgeneral-regs-only
done
aarch64-elf-gcc -T linker.ld -o kernel.elf -ffreestanding -nostdlib boot.o vectors.o sched.o uart.o kprintf.o dtb.o mm.o heap.o gic.o timer.o irq.o proc.o syscall.o elf.o user_elf.o kernel.o -lgcc
aarch64-elf-objcopy -O binary kernel.elf kernel.bin
qemu-system-aarch64 -M virt -cpu cortex-a53 -nographic -kernel kernel.bin
```

预期：

```
Hello GeOS Phase 5!
init user created
fork/exec/wait ready
[Init] Hello, PID 1
[Child] before exec
Hello from exec!
[Init] reaped child
[Init] Active ...
```

`fork` 后子进程返回 0、`exec` 后地址空间被替换、`wait` 回收并打印 `Active` 心跳，证明页表复制、夺舍与生命周期均正常。

> 清理：本阶段已移除 MMU 排错的 `pg0/mai/tcr` 中间打印，仅保留 `mmu: enabled`，保持输出简洁。
