# GeOS Phase 6 详解：用户态地基

> 本阶段的目标是"**跑真程序**"：用 `aarch64-elf-gcc` 编译的 freestanding C 程序
> 在 GeOS 上运行。它必须能带正确的启动现场执行、能崩而不拖垮内核、能扩展堆、
> 能算浮点。这些是用户态一切后续（libc、VFS、信号、COW）的公共地基。
>
> 对应《操作系统》里：异常的用户态隔离、ELF ABI 初始栈、execve 传参、FPU 现场、
> 堆（brk）、用户指针安全拷贝、系统调用表分发。

---

## 0. 与 phase5 的差异

| 维度 | phase5 | phase6（本阶段） | 原因 |
|------|--------|-------------------|------|
| 用户 fault | `common_sync_el0` 直接进 `handle_syscall`，非 SVC 异常打印后 `while(1)` 死机 | EL0 同步异常统一进 `handle_exception`，用户 abort（EC 0x20/21/24/25 且 SPSR 为 EL0）→ 打印 PID/PC/FAR/EC → 杀进程 → 调度继续 | 崩而不死机 |
| 杀进程回收 | 无 | `kill_current_process` + `TASK_KILLED` 状态 + `zombie_q` 延迟回收队列（kstack/pg_dir/fp_ctx 切走后统一释放） | 复用、防泄漏、不踩运行中栈 |
| 初始用户栈 | `regs->sp = 0x410000+4096`，无 argc/argv | `build_user_stack` 按 AAPCS64 写 `argc/argv[]/NULL/envp[]/NULL/auxv`，sp 16B 对齐 | 真程序读启动参数 |
| exec | `sys_exec(const char *name)`，`(void)name` 忽略参数 | `sys_execve(path, argv, envp)`：argv/envp 经 copy_from_user 逐项入核 | 传参 |
| 用户指针访问 | `handle_syscall` 直接 `buf[i]` 解引用 | `copy_from_user/copy_to_user` 逐页校验映射 + EL0 权限，坏指针 → `-EFAULT` | 安全 |
| 浮点 | 内核/用户同源 `-mgeneral-regs-only`，无 FP | `CPACR_EL1.FPEN=11` 放行 EL0；`struct fp_context` 上下文切换保存/恢复；内核保持无 FP，用户放开 | EL0 算浮点 |
| 堆 | 无 | task 增 `brk_start/brk`，`SYS_BRK` 按页增长/收缩 | malloc 地基 |
| 系统调用分发 | `switch(num)`，未实现打日志返回 -1 | 查 `sys_call_table`（越界 → `-ENOSYS`） | 可扩展、教学点 |
| 返回值约定 | 无统一约定 | 负 errno（Linux 风格：`-EFAULT`/`-ENOSYS`/`-EBADF`…） | libc 层可映射 |
| 用户程序 | 手写 `user_exec.S` 53 字节扁平二进制 | `aarch64-elf-gcc` 编译三个 C 演示程序（ELF 嵌入） | 跑真程序 |
| 异常返回 | `RESTORE_EL0/1` 用 `ldp x1,x2,[sp,#256]` 写 ELR/SPSR，**破坏用户 x1/x2** | 改用 x0/x1 暂存并在最后重新载入用户 x0/x1（修复了一个隐蔽 bug） | 寄存器保真 |

> **值得强调的 bug 修复**：phase5 的 `RESTORE_EL0` 在恢复完所有通用寄存器后，
> 又用 `ldp x1, x2, [sp,#256]` 把 ELR/SPSR 装进 x1/x2（供 `msr` 使用），
> 这会把用户现场里的 x1/x2 覆盖成 pc/pstate。phase5 的用户代码经过真实函数调用
> （`raw_syscall`），编译器把 x1/x2 当"调用后被破坏"，所以侥幸没暴露；
> phase6 把 syscall 内联进用户程序后，编译器假设 x1/x2 保持，于是崩溃。
> 修复：用 x0/x1 暂存 ELR/SPSR 写入系统寄存器后，再从栈上重新载入用户 x0/x1。

---

## 1. 文件清单（`diff -rq phase5/ phase6/`，排除构建产物）

```
Files phase5/Makefile and phase6/Makefile differ
Files phase5/elf.c and phase6/elf.c differ
Files phase5/kernel.c and phase6/kernel.c differ
Files phase5/mm.c and phase6/mm.c differ
Files phase5/mm.h and phase6/mm.h differ
Files phase5/proc.c and phase6/proc.c differ
Files phase5/proc.h and phase6/proc.h differ
Files phase5/sched.S and phase6/sched.S differ
Files phase5/syscall.c and phase6/syscall.c differ
Files phase5/syscall.h and phase6/syscall.h differ
Files phase5/vectors.S and phase6/vectors.S differ
Files phase5/user_elf.c and phase6/user_elf.c differ   (生成的字节数组)
Files phase5/user_elf.h and phase6/user_elf.h differ   (生成的声明)
Only in phase6: phase6.md                 (本文档)
Only in phase6: tools/regen_user.py       (新增：把用户 ELF 转 C 数组)
Only in phase6: user/                     (新增：geos.h、crt0.S、hello-args.c、crash.c、float.c、user.ld)
Only in phase5: user_exec.S               (phase5 的手写汇编演示程序，本阶段弃用，改由 user/crt0.S 承担)
```

未列入的文件（boot.S、dtb、gic、heap、irq、kprintf、linker.ld、pt_regs.h、timer、uart 等）
与 phase5 完全一致，本阶段不改动。`.o`/`kernel.elf`/`kernel.bin` 为构建产物，不算改动。

---

## 2. 用户 fault 隔离（任务 1.2 / 1.3）

### 2.1 `vectors.S`：EL0 同步异常改走 `handle_exception`

phase5 的 `common_sync_el0` 直接 `bl handle_syscall`，导致用户 fault 被当成"未知
syscall"打印后 eret 回去又 fault，死循环。phase6 改为统一入口，让内核在
`handle_exception` 里区分 SVC 与用户 fault：

```.S
common_sync_el0:
    SAVE_EL0                        /* 把 34 个寄存器压到内核栈，构成 pt_regs */
    mov  x0, sp                     /* x0 = pt_regs 指针，作为 handle_exception 的参数 */
    mov  x1, #0                     /* type 参数，本阶段未用 */
    /* Phase 6：EL0 同步异常统一走 handle_exception（SVC 与用户 fault 都在里面区分）。
       phase5 直接调 handle_syscall，导致用户 fault 被当作未知 syscall 打印后
       又 eret 回去反复触发，整机死循环。 */
    bl   handle_exception           /* 统一入口：0x15=SVC 分发；用户 abort 杀进程 */
    RESTORE_EL0                     /* 只有"还能继续跑"的路径才回到这里 */
```

### 2.2 `kernel.c handle_exception`：按 (EC, SPSR.M) 四象限区分

```c
    /* 同步异常统一入口（common_sync_el1 与 common_sync_el0 都会调进来）。
      Phase 6 关键改动：不再"一遇到非 SVC 异常就 while(1) 死机"，
      而是按 (EC, SPSR_EL1.M[3:2]) 区分用户/内核 fault：
        - SVC（EC 0x15）→ 系统调用分发
        - 用户同步 abort（EC 0x20/0x21/0x24/0x25 且 SPSR.M 为 EL0）→ 杀进程
        - 其余（内核态 fault）→ 打印诊断并停机（保持 Phase 5 行为） */
void handle_exception(struct pt_regs *regs, int type) {
    (void)type;
    unsigned long esr; __asm__ volatile("mrs %0, esr_el1" : "=r"(esr));
    unsigned long ec = (esr >> 26) & 0x3F;   /* 取 ESR 异常类编码 */
    unsigned long far; __asm__ volatile("mrs %0, far_el1" : "=r"(far));
    /* SPSR_EL1 的 M[3:0]：0b0000=EL0t，0b0100=EL1t，0b0101=EL1h。
       M[3:2]==0 即来自用户态（EL0）。 */
    int from_el0 = ((regs->pstate & 0xF) == 0);

    if (ec == 0x15) { handle_syscall(regs); return; }   /* 0x15=SVC，走系统调用分发 */

    if (from_el0 && (ec == 0x20 || ec == 0x21 || ec == 0x24 || ec == 0x25)) {
        /* 用户态同步 abort：打印现场（PID/PC/FAR/EC）并杀进程，不拖垮内核 */
        kill_current_process(regs, ec, far);
        return;   /* 不返回：进程已被回收并调度走 */
    }

    /* 内核态 fault（或其它 EL0 异常类）：保持 Phase 5 的打印 + 停机诊断 */
    kprintf("!!! Exception EC=0x%x PC=0x%x FAR=0x%x !!!\n", (int)ec, regs->pc, far);
    while (1) {}
}
```

- `from_el0`：`SPSR_EL1.M[3:2]==0` 表示从 EL0 陷入。用户进程的 pstate 初始为 0（EL0t）。
- 四个 EC 值：0x20/0x21 是取指 abort（Instruction Abort），0x24/0x25 是数据 abort
  （Data Abort），低/同 EL 的差异由 `from_el0` 二次过滤，写成"超集"保证覆盖。
- 内核 fault 保持 phase5 行为：打印 + `while(1)` 停机（教学阶段不尝试恢复内核自身错误）。

### 2.3 `proc.c`：共享回收辅助（任务 1.3）

杀进程与正常退出的资源回收收敛到共享辅助函数，杜绝两套逻辑漂移：

```c
    /* 把进程置为 ZOMBIE 并把其子进程收养给 PID 1（孤儿收养）。
      线程退出（thread_exit）与用户 fault 杀进程（kill_current_process）共用。 */
static void exit_process(struct task_struct *t, int code) {
    t->exit_code = code;
    t->state = TASK_ZOMBIE;
    for (int i = 0; i < MAX_TASKS; i++)
        if (tasks[i].parent_tid == t->tid) tasks[i].parent_tid = 1;
}

    /* 共享回收辅助：释放 task 的 kstack/pg_dir/fp_ctx 并把槽位置为 FREE。
       sys_wait 收割 ZOMBIE 子进程走这里；被杀进程（TASK_KILLED）的资源已移交
       zombie_q 延迟队列，reap_task 对其是空操作（字段已被清零），不会二次释放。 */
void reap_task(struct task_struct *t) {
    if (t->kstack) free_page(t->kstack);
    if (t->pg_dir) free_user_pgdir(t->pg_dir);
    if (t->fp_ctx) free_page(t->fp_ctx);
    t->kstack = 0; t->pg_dir = 0; t->fp_ctx = 0;
    t->state = TASK_FREE;
}
```

```c
    /* 杀进程延迟回收队列：kill_current_process 不能当场释放"正在运行的 kstack /
       正在使用的页表"——free_page 会往被释放页首写 free 链表指针，若那页正是当前
       内核栈或 TTBR0 仍指向的 L0 页表，就踩坏了正在执行/翻译的页。所以只登记、
       切走，等 schedule() 切到别的任务后（在别人栈上）再统一回收。 */
#define MAX_ZOMBIE_Q MAX_TASKS
struct zombie_q_entry {
    struct task_struct *t;      /* 被杀任务槽位（保持 KILLED 态，槽位不被复用） */
    unsigned long kstack;       /* 其内核栈 */
    unsigned long pg_dir;       /* 其用户页表 */
    unsigned long fp_ctx;       /* 其浮点上下文页 */
};
static struct zombie_q_entry zombie_q[MAX_ZOMBIE_Q];
static int zombie_q_n = 0;

    /* 把被杀任务的资源移交队列（task 字段清零，避免被 wait/reap_task 二次释放） */
static void queue_zombie_for_reap(struct task_struct *t) {
    if (zombie_q_n >= MAX_ZOMBIE_Q) return;   /* 防御：理论上不会满 */
    struct zombie_q_entry *e = &zombie_q[zombie_q_n++];
    e->t = t;
    e->kstack = t->kstack;
    e->pg_dir = (unsigned long)t->pg_dir;
    e->fp_ctx = t->fp_ctx;
    t->kstack = 0; t->pg_dir = 0; t->fp_ctx = 0;
}
```

```c
    /* 用户态同步 fault 的杀进程入口：
      打印 PID/PC/FAR/EC → 置 ZOMBIE+收养孤儿 → 登记延迟回收 → 调度走。
      Bug 修复：不在此刻释放运行中的栈/页表，而是移交 zombie_q，
      由 schedule() 切到别的任务后（reap_pending_zombies）在安全上下文里回收。 */
void kill_current_process(struct pt_regs *regs, unsigned long ec, unsigned long far) {
    kprintf("!!! User fault PID=%d PC=0x%x FAR=0x%x EC=0x%x !!!\n",
            current->tid, (int)regs->pc, (int)far, (int)ec);
    kprintf("!!! killing process %d, kernel keeps running\n", current->tid);
    exit_process(current, 128 + 11);   /* 教学：以"128+信号"风格模拟 SIGSEGV 死亡 */
    current->state = TASK_KILLED;      /* wait 跳过该状态，仅由延迟队列置回 FREE */
    queue_zombie_for_reap(current);    /* 资源移交队列，字段清零防二次释放 */
    irq_disable();
    schedule();
    while (1) {}
}
```

```c
    /* 由 schedule() 在 cpu_switch_to 之后调用：此时已运行在被调度者的栈/页表上，
       可以安全释放队列里所有被杀任务的资源，并把槽位置回 FREE。 */
void reap_pending_zombies(void) {
    while (zombie_q_n) {
        struct zombie_q_entry *e = &zombie_q[0];
        if (e->kstack) free_page(e->kstack);
        if (e->pg_dir) free_user_pgdir((unsigned long *)e->pg_dir);
        if (e->fp_ctx) free_page(e->fp_ctx);
        e->t->state = TASK_FREE;   /* 槽位可复用（此前保持 KILLED，不会被抢先重用） */
        for (int i = 1; i < zombie_q_n; i++) zombie_q[i - 1] = zombie_q[i];
        zombie_q_n--;
    }
}
```

- `exit_process`：置 ZOMBIE + 孤儿收养（子进程的 `parent_tid` 指到 PID 1），与
  `thread_exit` 完全同一条路径。
- **为什么不能当场回收运行中的资源**：被杀进程的 kstack 正是当前 CPU 正在执行的栈，
  其 pg_dir 仍是 TTBR0 指向的页表。`free_page` 会往页首写 free 链表指针——若写进
  栈页就踩了正在用的栈，若写进 L0 就破坏了正在翻译地址的页表，任何一次 alloc 或
  TLB miss 都会在 EL1 停机。**修复**：资源移交 `zombie_q`，`schedule()` 里
  `cpu_switch_to` 之后（已切换到别的任务的栈/页表）再统一 `free`。
- 状态机：被杀任务置 `TASK_KILLED`（wait 不收割它），延迟队列回收后置回 `TASK_FREE`，
  槽位才可复用——不会出现"队列还没回收、槽位就被新任务占用"的二次释放。
- `sys_wait` 收割 ZOMBIE 子进程时同样调 `reap_task`（见 5.2）。

---

## 3. 初始用户栈 ABI 与 exec 传参（任务 2.x）

### 3.1 `mm.h`：用户地址空间约定 + 新接口

```c
    /* 用户虚拟地址布局（Phase 6 约定）：
      0x400000 起  = 用户代码/数据（ELF 加载，多页）
      0x410000     = 用户栈（单页，向下生长）
      0x420000 起  = 堆（brk 区，每进程 brk_start/brk 记录） */
#define USER_CODE_BASE  0x400000UL
#define USER_STACK_BASE 0x410000UL
#define USER_HEAP_BASE  0x420000UL
```

```c
    /* 沿四级页表（L0→L1→L2→L3）逐级下钻，返回 vaddr 映射的物理页（未映射返回 0） */
unsigned long walk_user_pte(unsigned long *pg_dir, unsigned long vaddr);

    /* 安全拷贝：逐页校验用户指针在"当前进程页表"中映射且 EL0 可访问，
      越界/未映射返回 -EFAULT，绝不裸解引用坏指针。dst 为内核缓冲。 */
int copy_from_user(void *dst, const void *usr, unsigned long len);
int copy_to_user(void *usr, const void *src, unsigned long len);

    /* 按 AAPCS64 在用户栈页（0x410000，向下生长）构造初始现场：
      argc/argv[]/NULL/envp[]/NULL/auxv(AT_NULL) + 字符串，
      返回 16 字节对齐的初始 sp；失败返回 0。 */
unsigned long build_user_stack(unsigned long *pg_dir, const char *argv[], const char *envp[]);

    /* 释放 [start, end) 范围内所有已映射的用户 4KB 页（清 PTE + free_page） */
void free_range_pages(unsigned long *pg_dir, unsigned long start, unsigned long end);

    /* 浮点上下文：q0-q31（每个 128 位 = 2×64 位）+ FPCR + FPSR。
      每线程一页（4KB），挂到 task_struct.fp_ctx（物理地址）。 */
struct fp_context {
    unsigned long q[32][2];   /* q0..q31，共 512 字节 */
    unsigned long fpcr;       /* 浮点控制寄存器（舍入模式等） */
    unsigned long fpsr;       /* 浮点状态寄存器（标志位等） */
};
```

### 3.2 `mm.c build_user_stack`：按 AAPCS64 构造初始现场

```c
    /* build_user_stack：按 AAPCS64/Arm ELF ABI 在用户栈页构造初始现场：
      [sp+0]  argc
      [sp+8]  argv[0], argv[1], ..., argv[argc-1]
              argv 结尾 NULL
              envp[0], ..., envp[envc-1], envp 结尾 NULL
              auxv 一个 AT_NULL（8 字节 0）
      字符串本体也从栈顶向下拷入同一页；返回 16 字节对齐的初始 sp。
      这是 ELF 约定：用户 _start 从 sp 读 argc、argv=sp+8。 */
unsigned long build_user_stack(unsigned long *pg_dir, const char *argv[], const char *envp[]) {
    /* 先定位用户栈的物理页（0x410000 必须已在 pg_dir 中映射） */
    unsigned long sp_paddr = walk_user_pte(pg_dir, USER_STACK_BASE);
    if (!sp_paddr) return 0;
    unsigned long top = USER_STACK_BASE + PAGE_SIZE;   /* 0x411000，栈顶 */
    char *base = (char *)sp_paddr;                     /* 物理页映射到内核视角 */

    /* 1) 统计 argc/envc 与全部字符串总长 */
    int argc = 0, envc = 0;
    unsigned long slen = 0;
    while (argv && argv[argc]) { slen += user_strlen(argv[argc]) + 1; argc++; }
    while (envp && envp[envc]) { slen += user_strlen(envp[envc]) + 1; envc++; }

    /* 2) 预留指针数组区大小：argc + argv(N+1) + envp(N+1) + auxv(1) */
    unsigned long nwords = 1 + (argc + 1) + (envc + 1) + 1;
    unsigned long need = slen + nwords * 8;
    if (need > PAGE_SIZE) return 0;   /* 单页放不下，拒绝（教学简化） */

    /* 3) 从栈顶向下写字符串，同时记录每个字符串的起始地址 */
    unsigned long cur = top;
    unsigned long argv_p[16], envp_p[16];   /* 内核栈上的地址暂存（参数少） */
    for (int i = 0; i < argc; i++) {
        unsigned long l = user_strlen(argv[i]);
        cur -= l + 1;                       /* 预留 1 字节 '\0' */
        for (unsigned long k = 0; k < l + 1; k++)
            base[cur - USER_STACK_BASE + k] = argv[i][k];
        argv_p[i] = cur;
    }
    for (int i = 0; i < envc; i++) {        /* envp 同 argv，先写字符串 */
        unsigned long l = user_strlen(envp[i]);
        cur -= l + 1;
        for (unsigned long k = 0; k < l + 1; k++)
            base[cur - USER_STACK_BASE + k] = envp[i][k];
        envp_p[i] = cur;
    }

    /* 4) 字符串区下方写指针数组，从低到高依次是
         argc / argv指针..NULL / envp指针..NULL / auxv AT_NULL */
    unsigned long sp = (cur - nwords * 8) & ~15UL;   /* 16 字节对齐 */
    unsigned long *q = (unsigned long *)&base[sp - USER_STACK_BASE];
    *q++ = (unsigned long)argc;
    for (int i = 0; i < argc; i++) *q++ = argv_p[i];
    *q++ = 0;                              /* argv 数组结尾 NULL */
    for (int i = 0; i < envc; i++) *q++ = envp_p[i];
    *q++ = 0;                              /* envp 数组结尾 NULL */
    *q++ = 0;                              /* auxv: AT_NULL */
    return sp;
}
```

- 关键点：**字符串放高地址、指针数组放低地址**，`sp` 指向 argc，argv=sp+8。
- 写物理页而非虚拟地址：用户页此刻未必是"当前"进程页表，直接写 VA 可能 fault；
  通过 `walk_user_pte` 拿到物理页后，用内核的 identity 映射直接写物理内存。

### 3.3 `mm.c`：copy_from_user / copy_to_user

```c
    /* 判断用户地址页是否可安全访问：
      - 必须被当前进程页表映射为 4KB 页
      - 页描述符 AP 位必须为 01（EL0 可读写），保证 EL0 语义成立 */
static int user_page_accessible(unsigned long *pg_dir, unsigned long vaddr) {
    unsigned long l0e = pg_dir[0];
    if ((l0e & 3) != 3) return 0;                   /* L0[0] 未指向 L1 表 */
    unsigned long *l1 = (unsigned long *)(l0e & ~0xFFFUL);
    unsigned long l1e = l1[(vaddr >> 30) & 0x1FF];
    if ((l1e & 3) != 3) return 0;
    unsigned long *l2 = (unsigned long *)(l1e & ~0xFFFUL);
    unsigned long l2e = l2[(vaddr >> 21) & 0x1FF];
    if ((l2e & 3) != 3) return 0;   /* 2MB 块（内核 EL1）对用户不可用 */
    unsigned long *l3 = (unsigned long *)(l2e & ~0xFFFUL);
    unsigned long pte = l3[(vaddr >> 12) & 0x1FF];
    if ((pte & 3) != 3) return 0;   /* 该 4KB 页未映射 */
    if ((pte & (3UL << 6)) != PTE_USER_RW) return 0;  /* 必须 EL0 可读写 */
    return 1;
}

    /* 范围校验：len 字节 [addr, addr+len) 覆盖的每一页都必须可访问。 */
static int user_range_ok(unsigned long addr, unsigned long len) {
    if (len == 0) return 1;                 /* 零长度恒安全 */
    if (addr + len < addr) return 0;        /* 指针加法溢出，非法 */
    if (!current || !current->pg_dir) return 0;  /* 内核线程没有用户空间 */
    for (unsigned long a = addr & ~0xFFFUL; a < addr + len; a += PAGE_SIZE)
        if (!user_page_accessible(current->pg_dir, a)) return 0;
    return 1;
}

    /* copy_from_user：把用户地址 [usr, usr+len) 拷到内核缓冲 dst。
      先做整段范围校验，通过后再按字节拷贝 —— 因为校验保证这些地址在
      "当前进程页表"中都映射且 EL0 可访问，内核态用 EL1 访问同页不会 fault。 */
int copy_from_user(void *dst, const void *usr, unsigned long len) {
    if (!user_range_ok((unsigned long)usr, len)) return -EFAULT;
    for (unsigned long i = 0; i < len; i++)
        ((volatile unsigned char *)dst)[i] = ((volatile unsigned char *)usr)[i];
    return 0;
}

    /* copy_to_user：与 copy_from_user 方向相反（内核缓冲 → 用户地址）。 */
int copy_to_user(void *usr, const void *src, unsigned long len) {
    if (!user_range_ok((unsigned long)usr, len)) return -EFAULT;
    for (unsigned long i = 0; i < len; i++)
        ((volatile unsigned char *)usr)[i] = ((volatile unsigned char *)src)[i];
    return 0;
}
```

- 原理：先"验证"再"拷贝"。校验通过 = 该地址在当前进程页表里是 EL0 可读写页，
  而内核（EL1）访问 EL0 页不受 AP 限制（AP=01 表示 EL0/EL1 都可访问），所以
  随后的逐字节拷贝不会触发内核 fault，坏指针直接返回 `-EFAULT`。
- 设计取舍（D3）：真实 Linux 用"异常表 fixup"捕获 fault 后修正执行流；本项目
  用范围预校验，对教学场景足够，也便于 P10 引入 COW 时集中更新。

### 3.4 `proc.c`：sys_execve（任务 2.3）

```c
#define MAX_ARGV 16      /* 单个 execve 最多参数数 */
#define MAX_ARG_LEN 64   /* 单个参数字符串最长字节 */

static char kargv_buf[MAX_ARGV][MAX_ARG_LEN];  /* argv 字符串的内核缓冲 */
static const char *kargv[MAX_ARGV + 1];        /* 内核侧 argv 指针数组 */
static char kenvp_buf[MAX_ARGV][MAX_ARG_LEN];  /* envp 字符串的内核缓冲 */
static const char *kenvp[MAX_ARGV + 1];        /* 内核侧 envp 指针数组 */
```

```c
    /* 从用户空间拷贝一串 NUL 结尾字符串到内核缓冲（逐页校验，最多 max 字节含 NUL）。 */
static int strncpy_from_user(char *dst, const char *usr, unsigned long max) {
    unsigned long copied = 0;
    while (copied < max) {
        unsigned long page_end = (((unsigned long)usr + copied) & ~0xFFFUL) + PAGE_SIZE;
        unsigned long avail = page_end - ((unsigned long)usr + copied);
        unsigned long n = avail < (max - copied) ? avail : (max - copied);
        if (copy_from_user(dst + copied, usr + copied, n) < 0) return -EFAULT;
        for (unsigned long i = 0; i < n; i++)
            if (dst[copied + i] == '\0') return (int)(copied + i);
        copied += n;
    }
    dst[max - 1] = '\0';  /* 超长截断 */
    return (int)(max - 1);
}
```

```c
    /* sys_execve：以新镜像替换当前进程，并把 argv/envp 传进新程序的初始栈。
      path 目前是嵌入程序的名字（P8 接 VFS 前的占位来源）。
      Bug 修复：新镜像先在"全新页表"里备好（含新栈页），任何失败都只销毁新页表，
      旧镜像原样保留；全部成功后才释放旧页表并切换 ttbr0。 */
int sys_execve(struct pt_regs *regs, const char *path,
               const char **argv, const char **envp) {
    /* 1) 拷贝 path（用户字符串）到内核缓冲，用于查镜像 */
    char pathbuf[32];
    if (path) {
        if (strncpy_from_user(pathbuf, path, sizeof(pathbuf)) < 0) return -EFAULT;
    } else {
        pathbuf[0] = '\0';
    }
    unsigned int new_len = 0;
    const unsigned char *newprog = find_prog(pathbuf[0] ? pathbuf : 0, &new_len);
    if (!newprog) return -ENOENT;      /* 未知程序名 */

    /* 2) 拷贝 argv/envp 进内核缓冲（坏指针 → -EFAULT，此刻尚未动旧镜像） */
    if (copy_argv_envp(argv, envp) < 0) return -EFAULT;

    /* 3) 在全新页表里准备新镜像与新栈：失败只释放 new_pgdir，旧现场不受影响 */
    unsigned long *new_pgdir = create_user_pgdir();
    if (!new_pgdir) return -ENOMEM;
    unsigned long new_ustack = alloc_page();
    if (!new_ustack) { free_user_pgdir(new_pgdir); return -ENOMEM; }
    map_page(new_pgdir, USER_STACK_BASE, new_ustack, PTE_USER_RW);

    unsigned long entry = 0;
    if (elf_load(new_pgdir, newprog, new_len, &entry) != 0 || !entry) {
        free_user_pgdir(new_pgdir);   /* 连带释放 new_ustack（已映射在 L3） */
        return -ENOMEM;
    }
    unsigned long sp = build_user_stack(new_pgdir, kargv, kenvp);
    if (!sp) { free_user_pgdir(new_pgdir); return -ENOMEM; }

    /* 4) 全部就绪，才动旧现场：释放旧用户页（代码/栈/堆）与旧页表，换上新页表 */
    free_user_pgdir(current->pg_dir);
    current->pg_dir = new_pgdir;
    current->ustack = new_ustack;
    current->brk_start = USER_HEAP_BASE;  /* 新镜像从干净堆开始 */
    current->brk = USER_HEAP_BASE;

    /* 5) 立即把 TTBR0 切到新页表并刷 TLB（此后 eret 进入新地址空间） */
    __asm__ volatile("msr ttbr0_el1, %0; isb" :: "r"(new_pgdir));
    __asm__ volatile("tlbi vmalle1; dsb sy; isb");

    regs->pc = entry;
    regs->sp = sp;
    regs->pstate = 0;
    return 0;
}
```

- 执行顺序精心设计：**先拷参数（可能 -EFAULT），再在全新页表里备好新镜像
  （可能 -ENOMEM），最后才释放旧现场并切换 ttbr0**——任何一个失败点，旧程序都还在
  原样运行，绝不在 exec 失败后留下"代码被清空/堆被重置"的半死进程。
- 为什么用全新页表而非在旧页表里就地改：新镜像的 PT_LOAD 会落在旧代码页
  （0x400000+）上，就地映射必然覆盖旧 PTE、泄漏旧页；先备好再整体换页表，
  `free_user_pgdir(旧)` 一次性回收代码/栈/堆全部旧页，干净无泄漏。
- `find_prog` 按名字在"嵌入镜像表"（hello-args/crash/float）里查程序——P8 接 VFS
  后这里换成按路径打开文件。

### 3.5 `proc.c`：thread_create_user 用 build_user_stack（任务 2.4）

```c
int thread_create_user(const unsigned char *prog, unsigned int prog_len,
                       const char **argv) {
    (void)prog_len;
    int id = -1;
    for (int i = 1; i < MAX_TASKS; i++) if (tasks[i].state == TASK_FREE) { id = i; break; }
    if (id < 0) return -1;
    unsigned long kstack = alloc_page();
    unsigned long ustack = alloc_page();
    unsigned long fp = alloc_page();          /* 浮点上下文页（4KB/线程） */
    unsigned long *pgdir = create_user_pgdir();
    if (!kstack || !ustack || !fp || !pgdir) {   /* 任一失败，逐个回滚 */
        if (kstack) free_page(kstack);
        if (ustack) free_page(ustack);
        if (fp) free_page(fp);
        if (pgdir) free_user_pgdir(pgdir);
        return -1;
    }
    /* 映射用户栈页到 0x410000（EL0 RW），栈内容稍后由 build_user_stack 写入 */
    map_page(pgdir, USER_STACK_BASE, ustack, PTE_USER_RW);

    /* 加载程序镜像（ELF 按 PT_LOAD 逐页映射到 0x400000 起） */
    unsigned long entry = 0;
    if (elf_load(pgdir, prog, &entry) != 0 || !entry) {
        free_page(kstack); free_page(ustack); free_page(fp);
        free_user_pgdir(pgdir);
        return -1;
    }

    /* 按 AAPCS64 构造初始用户栈，得到 16 字节对齐的初始 sp */
    unsigned long sp = build_user_stack(pgdir, argv, 0);
    if (!sp) {
        free_page(kstack); free_page(ustack); free_page(fp);
        free_user_pgdir(pgdir);
        return -1;
    }

    struct task_struct *t = &tasks[id];
    t->tid = next_tid++; t->parent_tid = current->tid;
    t->kstack = kstack; t->ustack = ustack; t->pg_dir = pgdir;
    t->brk_start = USER_HEAP_BASE; t->brk = USER_HEAP_BASE;  /* 堆从 0x420000 起 */
    t->fp_ctx = fp;                    /* 新线程 FP 现场默认清零（fpcr/fpsr 亦为 0） */
    t->state = TASK_RUNNABLE;
    struct pt_regs *regs = (struct pt_regs *)(kstack + 4096 - sizeof(struct pt_regs));
    for (int i = 0; i < 31; i++) regs->x[i] = 0;
    regs->sp = sp;                     /* 用户 _start 从 sp 读 argc */
    regs->pc = entry;                  /* 程序入口 */
    regs->pstate = 0;                  /* EL0t */
    t->cpu_context.sp = (unsigned long)regs;
    t->cpu_context.pc = (unsigned long)ret_from_fork;
    return t->tid;
}
```

- 相比 phase5 的"把内核函数 fn 的字节拷到 0x400000"，这里改为加载**真正的 ELF
  镜像**：`.text/.rodata/.data` 都在镜像里，字符串字面量可用，程序可多页。
- `regs->sp = sp`（build_user_stack 的返回值），用户 `_start` 第一条指令 `mov x0, sp`
  就拿到了 argc/argv。

---

## 4. 浮点（任务 3.x）

### 4.1 `mm.c mmu_init`：CPACR_EL1 放行 EL0/EL1 浮点

```c
    /* 10) CPACR_EL1.FPEN=11（bit20/21 置 1）：放行 EL0/EL1 使用浮点/SIMD。
       若不配置，用户态执行任何 FP 指令都会触发 Undefined Instruction
       （ESR EC=0x00）trap 进内核，Phase 6 要求 EL0 能真正算浮点。
       内核自身编译带 -mgeneral-regs-only 永不碰 FP，故无需 lazy 方案。 */
    __asm__ volatile("msr cpacr_el1, %0" :: "r"(3UL << 20));
    __asm__ volatile("isb");
```

- `FPEN=0b11`（bit21:20）：bit21 放行 EL1，bit20 放行 EL0。CPACR 其他位保持 0
  （TTA=0 不对高级 SIMD/FP 陷阱；本项目不用 SVE，ZEN 无所谓）。

### 4.2 `sched.S cpu_switch_to`：切换时保存/恢复 FP 现场

```.S
    /* task_struct.fp_ctx 字段偏移（与 proc.h 布局一致，proc.c 有编译期校验） */
.equ FP_CTX_OFF, 160

cpu_switch_to:
    mov  x2, sp                   /* 借 x2 暂存当前 SP（stp 不能直接存 sp） */
    stp  x19, x20, [x0, #0]       /* 保存 x19,x20 → prev.cpu_context@0 */
    ...                           /* （x21-x29, fp, sp, pc 同 phase5） */
    str  x30,      [x0, #96]      /* x30(LR)=返回地址 → @96(pc) */

    /* ---- 保存浮点现场（eager，Phase 6 新增）----
       只对用户线程（fp_ctx != 0）保存；内核线程无 FP 页且内核不用 FP，跳过。
       内核编译带 -mgeneral-regs-only，内核代码永不污染浮点寄存器，
       因此切走时的 FP 值就是该用户任务自己的状态。 */
    ldr  x3, [x0, #FP_CTX_OFF]    /* prev->fp_ctx */
    cbz  x3, 2f                   /* 无 FP 上下文则跳过保存 */
    stp  q0,  q1,  [x3, #0]       /* q0,q1 → fp_ctx+0（q 寄存器每个 16 字节） */
    stp  q2,  q3,  [x3, #32]
    stp  q4,  q5,  [x3, #64]
    stp  q6,  q7,  [x3, #96]
    stp  q8,  q9,  [x3, #128]
    stp  q10, q11, [x3, #160]
    stp  q12, q13, [x3, #192]
    stp  q14, q15, [x3, #224]
    stp  q16, q17, [x3, #256]
    stp  q18, q19, [x3, #288]
    stp  q20, q21, [x3, #320]
    stp  q22, q23, [x3, #352]
    stp  q24, q25, [x3, #384]
    stp  q26, q27, [x3, #416]
    stp  q28, q29, [x3, #448]
    stp  q30, q31, [x3, #480]     /* q30,q31 → +480 */
    mrs  x4, fpcr                 /* 读浮点控制寄存器（舍入模式等） */
    mrs  x5, fpsr                 /* 读浮点状态寄存器（标志位等） */
    str  x4, [x3, #512]           /* fpcr→+512（stp/ldp 立即数限 ±504，改用 str） */
    str  x5, [x3, #520]           /* fpsr→+520（与 struct fp_context 一致） */
2:
    /* ---- 恢复浮点现场 ---- */
    ldr  x3, [x1, #FP_CTX_OFF]    /* next->fp_ctx */
    cbz  x3, 3f                   /* 无 FP 上下文（内核线程）则跳过恢复 */
    ldp  q0,  q1,  [x3, #0]
    ...                           /* （16 条 ldp 对称读回 q0-q31） */
    ldp  q30, q31, [x3, #480]
    ldr  x4, [x3, #512]           /* 读回 fpcr */
    ldr  x5, [x3, #520]           /* 读回 fpsr */
    msr  fpcr, x4                 /* 写回浮点控制寄存器 */
    msr  fpsr, x5                 /* 写回浮点状态寄存器 */
3:
    ldp  x19, x20, [x1, #0]       /* 恢复 next.cpu_context（同 phase5） */
    ...
```

- eager 方案（D5）：每次切换都存，代价是每线程一页（4KB）内存，换来的正确性
  与教学清晰度；文档把 lazy（首用陷阱+惰性存）列为进阶。
- `q` 寄存器每个 128 位，`stp q, q` 立即数偏移为 16 的倍数，`#0..#480` 全覆盖。
- fpcr/fpsr 在偏移 512/520，与 `struct fp_context` 布局严格对应。

### 4.3 `vectors.S ret_from_fork`：新用户线程首次切入时恢复 FP

```.S
    /* 供 proc.c 首次切入用户线程：sp 已指向 pt_regs，
       先恢复该线程的浮点现场（thread_create_user/fork 时初始化的 fp_ctx），
       再直接恢复通用寄存器并 eret 到 EL0。 */
.global ret_from_fork
ret_from_fork:
    ldr  x0, =current             /* 取 current 指针的地址 */
    ldr  x0, [x0]                 /* current */
    ldr  x0, [x0, #160]           /* current->fp_ctx（偏移与 proc.h 一致） */
    cbz  x0, 9f                   /* 无 FP 上下文则跳过 */
    ldp  q0,  q1,  [x0, #0]       /* 读回 q0..q31（与 sched.S 的布局一致） */
    ...
    ldp  q30, q31, [x0, #480]
    ldr  x1, [x0, #512]           /* 读回 fpcr（ldp 立即数限 ±504，改用 ldr） */
    ldr  x2, [x0, #520]           /* 读回 fpsr */
    msr  fpcr, x1
    msr  fpsr, x2
9:
    RESTORE_EL0                   /* 恢复通用寄存器并 eret 进 EL0 */
```

- 为什么首次切入也要恢复：新用户线程的 fp_ctx 是 `alloc_page` 清零页（fpcr/fpsr=0），
  如果直接 eret，FP 寄存器里还是上一个任务留下的值；恢复清零页保证新任务 FP 状态干净。

### 4.4 `vectors.S`：RESTORE_EL0/EL1 修复（寄存器保真）

```.S
    /* 恢复现场（回到 EL0）：在 RESTORE_EL1 基础上，额外恢复 sp_el0（用户栈指针）。
       同样在最后重新载入用户 x0/x1，避免用 x0/x1 写 ELR/SPSR/sp_el0 时破坏它们 */
.macro RESTORE_EL0
    ldp  x0,  x1,  [sp, #0]       /* 逆序读回 x0-x30 */
    ldp  x2,  x3,  [sp, #16]
    ...
    ldr  x30,      [sp, #240]
    ldr  x0,  [sp, #248]           /* 暂存用户 SP 到 x0 */
    msr  sp_el0, x0                /* 写回 sp_el0，用户程序栈不丢 */
    ldr  x0,  [sp, #256]           /* 暂存 ELR 到 x0 */
    ldr  x1,  [sp, #264]           /* 暂存 SPSR 到 x1 */
    msr  ELR_EL1, x0
    msr  SPSR_EL1, x1
    ldp  x0,  x1,  [sp, #0]        /* 重新载入用户 x0,x1（覆盖暂存值） */
    add  sp, sp, #272
    eret
.endm
```

- **为什么这是必须修的**：异常返回必须把 34 个寄存器全部还原给用户。但 `msr ELR/SPSR`
  需要先有个寄存器装着目标值。旧写法用 `ldp x1,x2,[sp,#256]` 直接装，等于把用户
  x1/x2 覆盖成了 pc/pstate。新写法先全部恢复，再用 x0/x1 写系统寄存器，**最后**
  重新从栈读回用户 x0/x1，保证 34 个寄存器全部保真。

### 4.5 `Makefile`：内核无 FP、用户有 FP

```make
    # 内核编译：保持 -mgeneral-regs-only（内核永不使用浮点/SIMD 寄存器，
    # 这样上下文切换只需保存用户任务自己的 FP 现场，见 sched.S）
CFLAGS  := -g -std=gnu99 -ffreestanding -O0 -Wall -Wextra -mgeneral-regs-only
ASFLAGS := -g
LDFLAGS := -g -T linker.ld -ffreestanding -nostdlib -lgcc

    # 用户程序编译：放开浮点（Phase 6 要求 EL0 能真正算浮点）
UCFLAGS := -g -std=gnu99 -ffreestanding -O0 -Wall -Wextra
```

- 内核若用 FP，编译器会在任意地方偷偷生成 NEON 指令，那么切走时的 FP 寄存器就
  不再是纯用户状态——必须为内核也保存 FP。保持 `-mgeneral-regs-only` 让"内核永不
  污染 FP"成立，eager 保存才简单正确。

---

## 5. brk 堆 与 分发/约定（任务 4.x / 5.x）

### 5.1 `proc.h`：task_struct 新增字段

```c
struct task_struct {
    struct cpu_context cpu_context;  /* 0x00 起，104 字节（13×8） */
    int state;                       /* 0x68 */
    int tid;                         /* 0x6c */
    int parent_tid;                  /* 0x70 */
    int exit_code;                   /* 0x74 */
    unsigned long kstack;            /* 0x78 内核栈 */
    unsigned long ustack;            /* 0x80 用户栈物理页 */
    unsigned long *pg_dir;           /* 0x88 用户页表（NULL=内核线程） */
    unsigned long brk_start;         /* 0x90 堆起始（只增不减的界限） */
    unsigned long brk;               /* 0x98 当前程序断点 */
    unsigned long fp_ctx;            /* 0xa0 浮点上下文页（物理地址，0=无） */
};
    /* 注意：fp_ctx 必须位于偏移 0xa0，sched.S 中 FP_CTX_OFF=160 与其一致，
       proc.c 里有编译期校验（offsetof）。改字段顺序需同步改 sched.S。 */
```

- `fp_ctx` 的偏移被 sched.S 写死成 160，proc.c 里用
  `typedef char fp_ctx_offset_ok[offsetof(...)==160 ? 1 : -1]` 做编译期断言，
  防止改结构体后汇编与 C 漂移。

### 5.2 `proc.c sys_brk` + `sys_fork`/`sys_wait` 的配合（任务 4.x）

```c
    /* sys_brk：调整程序断点。addr==0 返回当前断点（查询）；否则增长按页映射、
      收缩按页释放，返回新断点。越界（低于堆底）保持原断点不变。 */
long sys_brk(unsigned long addr) {
    if (addr == 0) return current->brk;
    if (addr < current->brk_start) return current->brk;
    unsigned long old_end = (current->brk + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);
    unsigned long new_end = (addr + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);
    if (new_end > old_end) {
        for (unsigned long v = old_end; v < new_end; v += PAGE_SIZE) {
            unsigned long p = alloc_page();
            if (!p) return -ENOMEM;
            map_page(current->pg_dir, v, p, PTE_USER_RW);
        }
    } else if (new_end < old_end) {
        free_range_pages(current->pg_dir, new_end, old_end);
    }
    current->brk = addr;
    return current->brk;
}
```

```c
    /* 复制父进程的所有用户 4KB 页（代码/栈/堆）到子页表，失败返回 -1。
      只遍历 L1[0] 私有低半的 L2→L3，内核高半（L1[1]）共享、不复制。 */
static int copy_user_pages(unsigned long *dst_pgdir) {
    unsigned long l0e = current->pg_dir[0];
    if ((l0e & 3) != 3) return 0;
    unsigned long *l1 = (unsigned long *)(l0e & ~0xFFFUL);
    unsigned long l1e = l1[0];
    if ((l1e & 3) != 3) return 0;
    unsigned long *l2 = (unsigned long *)(l1e & ~0xFFFUL);
    for (int l2i = 0; l2i < 512; l2i++) {
        if ((l2[l2i] & 3) != 3) continue;      /* 只处理 L3 表描述符 */
        unsigned long *l3 = (unsigned long *)(l2[l2i] & ~0xFFFUL);
        for (int l3i = 0; l3i < 512; l3i++) {
            if ((l3[l3i] & 3) != 3) continue;  /* 未映射页跳过 */
            unsigned long src = l3[l3i] & ~0xFFFUL;
            unsigned long dst = alloc_page();
            if (!dst) return -1;               /* 失败由调用方整体回滚 */
            for (int k = 0; k < PAGE_SIZE; k++)
                ((volatile char *)dst)[k] = ((volatile char *)src)[k];
            unsigned long vaddr = ((unsigned long)l2i << 21) | ((unsigned long)l3i << 12);
            map_page(dst_pgdir, vaddr, dst, PTE_USER_RW);
        }
    }
    return 0;
}
```

```c
    /* sys_fork 内部（片段）：继承父进程的 brk 区间与 FP 现场 */
    if (copy_user_pages(pgdir) != 0) {   /* 全量复制用户页，失败整体回滚 */
        free_page(kstack);
        free_page(fp);
        free_user_pgdir(pgdir);          /* free_user_pgdir 连带释放已复制页 */
        return -1;
    }
    if (current->fp_ctx)                 /* 复制父进程 FP 现场到子进程的 FP 页 */
        for (int i = 0; i < (int)(sizeof(struct fp_context) / 8); i++)
            ((volatile unsigned long *)fp)[i] = ((volatile unsigned long *)current->fp_ctx)[i];
    ...
    t->brk_start = current->brk_start;   /* 子进程继承父进程的堆区间 */
    t->brk = current->brk;
    t->fp_ctx = fp;
```

- `sys_brk`：`addr==0` 是查询，返回当前断点；增长按页 `map_page`，收缩
  `free_range_pages`（清 PTE + free_page）；低于堆底拒绝。
- `sys_fork`：从 phase5 的"只复制 0x400000/0x410000 两页"泛化为**复制所有用户页**
  （代码/栈/堆），同时继承 `brk_start/brk` 与 FP 现场，保证 fork 后子进程堆独立可用。
- `sys_wait` 收割时也走 `reap_task`（见 2.3），与杀进程同一套回收，无重复代码。

### 5.3 `syscall.h`：系统调用号 + errno 常量

```c
    /* 系统调用号（沿用 Linux AArch64 ABI 的编号） */
#define SYS_WRITE   64
#define SYS_EXIT    93
#define SYS_BRK     214
#define SYS_FORK    220
#define SYS_EXECVE  221
#define SYS_GETPID  172
#define SYS_WAIT    260

    /* 表长：覆盖最大编号 SYS_WAIT(260)，未实现项填 NULL 由分发返回 -ENOSYS */
#define SYS_CALL_TABLE_SIZE 300

    /* ---- errno 常量（Linux 值，Phase 6 起内核以负 errno 返回） ---- */
#define ENOMEM  12  /* 内存不足 */
#define EFAULT  14  /* 非法地址（坏指针） */
#define EBADF   9   /* 非法文件描述符 */
#define ECHILD  10  /* 没有子进程 */
#define ENOENT  2   /* 无此文件 */
#define ENOSYS  38  /* 系统调用未实现 */
```

### 5.4 `syscall.c`：sys_call_table 分发（任务 5.1）

```c
    /* 统一回调签名：regs 是当前陷入内核的现场，a0-a2 是 x0-x2 传参 */
typedef long (*syscall_fn)(struct pt_regs *regs, long a0, long a1, long a2);

    /* write：fd 必须是 1/2（stdout/stderr）。buf 是用户指针，必须经 copy_from_user
      逐块拷进内核缓冲再送 UART，绝不裸解引用用户地址（坏指针 → -EFAULT）。 */
static long sys_write_fn(struct pt_regs *regs, long fd, long buf, long len) {
    (void)regs;
    if (fd != 1 && fd != 2) return -EBADF;
    char wbuf[256];                  /* 内核栈缓冲，分块拷贝 */
    long total = 0;
    while (total < len) {
        unsigned long n = (unsigned long)(len - total);
        if (n > 256) n = 256;
        if (copy_from_user(wbuf, (const void *)(buf + total), n) < 0) return -EFAULT;
        for (unsigned long i = 0; i < n; i++) uart_putchar(wbuf[i]);
        total += (long)n;
    }
    return total;                    /* 成功返回写入字节数 */
}

    /* 系统调用表：下标即系统调用号，未实现项为 NULL（分发时 → -ENOSYS）。
      设计目标（D7）：P7 起系统调用快速增长，查表比 switch 更可维护。 */
static const syscall_fn sys_call_table[SYS_CALL_TABLE_SIZE] = {
    [SYS_WRITE]   = sys_write_fn,
    [SYS_EXIT]    = sys_exit_fn,
    [SYS_GETPID]  = sys_getpid_fn,
    [SYS_FORK]    = sys_fork_fn,
    [SYS_EXECVE]  = sys_execve_fn,
    [SYS_WAIT]    = sys_wait_fn,
    [SYS_BRK]     = sys_brk_fn,
};

    /* x0-x7 传参，x8 为调用号，返回值放 x0（通过 regs->x[0] 返回 EL0） */
void handle_syscall(struct pt_regs *regs) {
    long num = regs->x[8];
    long ret;
    if (num < 0 || num >= SYS_CALL_TABLE_SIZE || !sys_call_table[num])
        ret = -ENOSYS;               /* 越界或未实现：负 errno，不崩内核 */
    else
        ret = sys_call_table[num](regs, regs->x[0], regs->x[1], regs->x[2]);
    regs->x[0] = ret;                /* 返回值写回 x0，经 RESTORE_EL0 回到用户态 */
}
```

- 用 C99 指定初始化器（`[SYS_WRITE] = ...`）填表，未实现项为 NULL；越界/空项返回
  `-ENOSYS`（= -38）。
- **负 errno 约定（任务 5.2）**：成功返回非负（write 返回字节数），失败返回负 errno。
  用户侧 libc（P7）约定 `ret<0 → errno=-ret, return -1`。
- **裸指针审计（任务 5.3）**：write 的 buf、wait 的 status、execve 的 path/argv/envp
  全部经 copy_from_user/copy_to_user；brk/fork/exit/getpid 不涉及用户指针，无裸解引用。

### 5.5 `elf.c`：去扁平回退，只认 ELF（带越界检查）

```c
    /* elf.c — 极简 ELF64 加载器（教学版，仅处理 PT_LOAD）
      Phase 6 修复：① 越界检查（data_len 防读越镜像数组）；
      ② 支持非页对齐的 p_vaddr/p_offset（正确把文件字节摆到页内偏移）。 */
#include "elf.h"
#include "mm.h"
#include "kprintf.h"
...
int elf_load(unsigned long *pg_dir, const unsigned char *elf_data,
             unsigned long data_len, unsigned long *entry) {
    struct elfhdr *eh = (struct elfhdr *)elf_data;
    if (eh->e_ident[0] != 0x7f || eh->e_ident[1] != 'E' || eh->e_ident[2] != 'L' || eh->e_ident[3] != 'F') {
        /* 不是 ELF 幻数：Phase 6 起用户程序一律由 gcc 编译为 ELF，非 ELF 直接拒绝 */
        return -1;
    }
    /* 越界检查：头部与程序头表必须完整落在镜像数组内 */
    if (data_len < sizeof(struct elfhdr)) return -1;
    if (eh->e_phoff > data_len || eh->e_phnum > (data_len - eh->e_phoff) / eh->e_phentsize)
        return -1;

    *entry = eh->e_entry;            /* 入口地址：gcc 链接到 0x400000 后为 0x400000 */
    struct phdr *ph = (struct phdr *)(elf_data + eh->e_phoff);
    for (int i = 0; i < eh->e_phnum; i++) {
        if (ph[i].p_type != PT_LOAD) continue;
        unsigned long vaddr = ph[i].p_vaddr;
        unsigned long memsz = ph[i].p_memsz;
        unsigned long filesz = ph[i].p_filesz;
        unsigned long offset = ph[i].p_offset;
        /* 越界检查：文件区间 [offset, offset+filesz) 必须在镜像数组内，且不溢出 */
        if (offset > data_len || filesz > data_len - offset) return -1;
        /* 按页分配并映射。用"页基址"映射、按"页内偏移"拷贝，支持非对齐段 */
        for (unsigned long off = 0; off < memsz; off += 4096) {
            unsigned long va = vaddr + off;         /* 段内游标（首页可能不对齐） */
            unsigned long page = va & ~0xFFFUL;     /* 本页虚拟基址 */
            unsigned long paddr = alloc_page();
            if (!paddr) return -1;
            map_page(pg_dir, page, paddr, (1UL<<6));  /* EL0 RW */
            /* 计算本页与"文件内容"的重叠区间 [lo, hi)：文件字节对应 VA [p_vaddr, p_vaddr+filesz) */
            unsigned long lo = va;
            unsigned long hi = va + 4096;
            if (hi > vaddr + memsz) hi = vaddr + memsz;
            if (hi > vaddr + filesz) hi = vaddr + filesz;
            if (lo < hi) {
                /* 本页内第 (lo-page) 字节 ← 文件里第 (offset + lo - vaddr) 字节 */
                for (unsigned long k = 0; k < hi - lo; k++)
                    ((volatile unsigned char *)paddr)[(lo - page) + k] =
                        elf_data[offset + (lo - vaddr) + k];
            }
            /* hi..memsz 的剩余区保持零（alloc_page 已清零），满足 .bss 语义 */
        }
        kprintf("elf: load vaddr=0x%x filesz=%d memsz=%d\n", vaddr, (int)filesz, (int)memsz);
    }
    return 0;
}
```

- 删除了 phase5 的"扁平二进制回退"（那个分支引用旧的 `user2_elf_len` 符号）：
  本阶段所有用户程序都是 gcc 编译的 ELF，非 ELF 直接拒绝。
- **越界检查**：`data_len`（= `prog_*_len`）参与头部/程序头表/文件区间三段校验，
  任何越读都返回 -1，不再可能读穿嵌入数组。
- **非对齐段**：老代码按 `vaddr+off` 映射却在页偏移 0 拷字节，只对 `p_vaddr≡p_offset
  ≡0(mod 4096)` 的段正确；新代码用页基址映射、页内偏移 `(lo-page)` 拷贝，任意
  对齐的 PT_LOAD 都正确。
- `memsz > filesz` 的部分（.bss）不拷贝——`alloc_page` 返回清零页，天然满足
  C 语义"未初始化全局为 0"。

---

## 6. 演示程序与构建流程（任务 6.1）

### 6.1 `user/geos.h`：用户侧公共头（syscall 封装 + 极简打印）

```c
    /* user/geos.h — 用户程序公共头：系统调用封装 + 极简打印
       freestanding（无 libc），供三个演示程序共用。 */
#define SYS_WRITE   64
#define SYS_EXIT    93
#define SYS_BRK     214
#define SYS_FORK    220
#define SYS_EXECVE  221
#define SYS_GETPID  172
#define SYS_WAIT    260

    /* 原始系统调用：x8=调用号，x0-x2=参数，返回值在 x0 */
static inline long geos_syscall(long n, long a0, long a1, long a2) {
    register long x8 asm("x8") = n;
    register long x0 asm("x0") = a0;
    register long x1 asm("x1") = a1;
    register long x2 asm("x2") = a2;
    asm volatile("svc #0" : "+r"(x0) : "r"(x8), "r"(x1), "r"(x2) : "memory");
    return x0;
}
```

- 注意这与内核的 `raw_syscall` 完全同构。用户程序能内联它，正是因为 4.4 修掉了
  RESTORE 破坏 x1/x2 的问题——编译器可以放心假设 svc 前后这些寄存器保值。

### 6.2 `user/crt0.S`：用户程序入口（读 argc/argv）

```.S
    /* user/crt0.S — 用户程序入口（AArch64 ELF ABI 约定）
      内核构造的初始栈按 AAPCS64 布局：sp 指向 argc，argv = sp+8。
      _start 读出 argc/argv 后调用 C 的 main(argc, argv)，main 返回则 exit(0)。 */
.section .text
.global _start
_start:
    mov  x0, sp          /* x0 = 初始 sp（指向 argc） */
    add  x1, x0, #8      /* x1 = argv = sp + 8（跳过 argc 一词） */
    ldr  x0, [x0]        /* x0 = argc = *(unsigned long*)sp */
    bl   main            /* main(argc, argv) */
    mov  x8, #93         /* 系统调用 93 = exit */
    mov  x0, #0          /* 退出码 0 */
    svc  #0              /* 陷入内核退出 */
1:  b    1b              /* 不应到达，保险死循环 */
```

### 6.3 `user/hello-args.c`：主演示程序

```c
int main(int argc, char *argv[]) {
    /* 0) 打印内核构造的启动参数（验证 build_user_stack 的 ABI 布局） */
    geos_putstr("[init] hello-args: argc=");
    geos_putdec(argc);
    geos_putstr("\n");
    for (int i = 0; i < argc; i++) {
        geos_putstr("  argv[");
        geos_putdec(i);
        geos_putstr("] = ");
        geos_putstr(argv[i]);
        geos_putstr("\n");
    }

    /* execve 自我重载后以 argv[1]="exec" 进入：打印后就循环，不再 exec */
    if (argc >= 2 && argv[1][0] == 'e') {
        for (;;) {
            geos_putstr("[init] Active (after exec)\n");
            for (volatile long i = 0; i < 800000; i++);
        }
    }

    /* 1) brk 演示：查询断点 → 增长一页 → 向堆写入 → 验证可读写 */
    long brk0 = geos_syscall(SYS_BRK, 0, 0, 0);
    long brk1 = geos_syscall(SYS_BRK, brk0 + 4096, 0, 0);
    geos_putstr("[init] brk 0x");
    geos_puthex((unsigned long)brk0);
    geos_putstr(" -> 0x");
    geos_puthex((unsigned long)brk1);
    geos_putstr("\n");
    volatile char *heap = (volatile char *)brk0;
    heap[0] = 'H'; heap[1] = 'i'; heap[2] = '!'; heap[3] = '\n';
    geos_putstr("[init] heap write: ");
    geos_putchar(heap[0]); geos_putchar(heap[1]); geos_putchar(heap[2]);
    geos_putstr("\n");

    /* 2) EFAULT 演示：write 传一个未映射的坏指针，应返回 -14 而不崩内核 */
    long r = geos_syscall(SYS_WRITE, 1, 0xffff0000, 10);
    geos_putstr("[init] bad-ptr write -> ");
    geos_putdec(r);
    geos_putstr(" (expect -14)\n");

    /* 3) ENOSYS 演示：未知系统调用号 999，应返回 -38 */
    long r2 = geos_syscall(999, 0, 0, 0);
    geos_putstr("[init] unknown syscall -> ");
    geos_putdec(r2);
    geos_putstr(" (expect -38)\n");

    /* 4) fork + wait：子进程打印后正常退出（码 7），父进程收割 */
    long pid = geos_syscall(SYS_FORK, 0, 0, 0);
    if (pid == 0) {
        long mypid = geos_syscall(SYS_GETPID, 0, 0, 0);
        geos_putstr("[child] forked, pid=");
        geos_putdec(mypid);
        geos_putstr("\n");
        geos_syscall(SYS_EXIT, 7, 0, 0);   /* 退出码 7 */
    } else {
        long st = 0;
        long got = geos_syscall(SYS_WAIT, (long)&st, 0, 0);
        geos_putstr("[init] wait() -> pid ");
        geos_putdec(got);
        geos_putstr(", status ");
        geos_putdec(st);
        geos_putstr("\n");
    }

    /* 5) execve 演示：exec 自己，argv 换成 {"hello-args","exec"} */
    char name0[] = "hello-args";
    char name1[] = "exec";
    char *newargv[] = { name0, name1, 0 };
    long e = geos_syscall(SYS_EXECVE, (long)name0, (long)newargv, 0);
    geos_putstr("[init] exec failed rc=");
    geos_putdec(e);
    geos_putstr("\n");
    for (;;) {
        geos_putstr("[init] Active (exec failed)\n");
        for (volatile long i = 0; i < 800000; i++);
    }
    return 0;
}
```

### 6.4 `user/crash.c`：故意 NULL 解引用

```c
int main(int argc, char *argv[]) {
    (void)argc; (void)argv;
    long pid = geos_syscall(SYS_GETPID, 0, 0, 0);
    geos_putstr("[crash] pid ");
    geos_putdec(pid);
    geos_putstr(" about to deref NULL...\n");
    volatile int *p = (volatile int *)0;
    *p = 42;   /* 写地址 0 → 该页未映射 → EL0 Data Abort（FAR=0）→ 内核杀进程 */
    geos_putstr("[crash] survived?!\n");   /* 不应执行到 */
    geos_syscall(SYS_EXIT, 1, 0, 0);
    return 0;
}
```

### 6.5 `user/float.c`：浮点计算（两个不同种子验证现场不串）

```c
int main(int argc, char *argv[]) {
    int seed = 1;
    if (argc > 1) seed = atoi_simple(argv[1]);
    double acc = seed * 1.5 + 0.5;   /* 浮点初始化：不同种子初值不同（2.0 / 3.5） */
    long pid = geos_syscall(SYS_GETPID, 0, 0, 0);
    geos_putstr("[float] pid ");
    geos_putdec(pid);
    geos_putstr(" seed ");
    geos_putdec(seed);
    geos_putstr(" acc0=");
    geos_putdec((int)acc);
    geos_putstr("\n");

    long iter = 0;
    for (;;) {
        acc = acc * 1.0000001 + 0.0000005;   /* 纯浮点运算，长时间占用 FP 寄存器 */
        iter++;
        if ((iter % 3000000) == 0) {
            geos_putstr("[float] iter=");
            geos_putdec(iter);
            geos_putstr(" acc~");
            geos_putdec((int)acc);            /* double→int 需要 FCVT，验证 FPU 可用 */
            geos_putstr("\n");
        }
    }
    return 0;
}
```

- `kernel_main` 用种子 1、2 各建一个 float 进程，两个进程轮转时若 FP 现场没保存好，
  彼此的 `acc` 会串——实测输出里两个进程的 acc 各自单调增长且不交叉，即验证
  cpu_switch_to 的 FP 保存/恢复正确。

### 6.6 `user/user.ld`：用户程序链接脚本

```c
    /* user/user.ld — 用户程序链接脚本
      用户程序从 0x400000 起（与内核约定的用户代码基址一致），
      各节连续紧凑布局（配合 -z max-page-size=4096，避免默认 64KB 页对齐产生的空洞），
      入口 _start。 */
ENTRY(_start)

SECTIONS {
    . = 0x400000;
    .text : { *(.text*) }
    .rodata : { *(.rodata*) }
    .data : { *(.data*) }
    .bss : { *(.bss*) }
}
```

- 用通配符 `*(.text*)`/`*(.rodata*)` 吸收 gcc 生成的 `.text.startup`、
  `.rodata.str1.8` 等同名子节，避免被当作"孤儿节"放到别处。

### 6.7 `tools/regen_user.py`：ELF → C 数组

```python
#!/usr/bin/env python3
"""tools/regen_user.py — 把 user/ 下编译出的三个演示 ELF 转成 C 数组，嵌入内核。"""
import pathlib

# (C 数组变量名, ELF 路径)
ENTRIES = [
    ("hello", "user/hello-args.elf"),
    ("crash", "user/crash.elf"),
    ("float", "user/float.elf"),
]

for name, path in ENTRIES:
    data = pathlib.Path(path).read_bytes()
    h_lines.append(f"extern unsigned char prog_{name}[];")
    h_lines.append(f"extern unsigned int prog_{name}_len;")
    c_lines.append(f"unsigned char prog_{name}[] = {{{','.join(hex(b) for b in data)}}};")
    c_lines.append(f"unsigned int prog_{name}_len = {len(data)};")
    print(f"regen-user: {path} -> {len(data)} bytes")

pathlib.Path("user_elf.h").write_text("\n".join(h_lines) + "\n")
pathlib.Path("user_elf.c").write_text("\n".join(c_lines) + "\n")
```

- 生成的两个文件 `user_elf.h`/`user_elf.c` 是字节数组（内容随程序改变，改 `user/*.c`
  后执行 `make regen-user` 重新生成即可），源码里不手工维护。

### 6.7b `user_elf.h` / `user_elf.c`：生成的嵌入数组（格式示例）

```c
/* user_elf.h — 三个演示程序的 ELF 镜像声明，由 tools/regen_user.py 生成 */
extern unsigned char prog_hello[];
extern unsigned int prog_hello_len;
extern unsigned char prog_crash[];
extern unsigned int prog_crash_len;
extern unsigned char prog_float[];
extern unsigned int prog_float_len;
```

```c
/* user_elf.c — 三个演示程序的 ELF 镜像（字节数组），由 tools/regen_user.py 生成。
   内容就是 user/*.elf 的原始字节，交给内核的 elf_load 逐 PT_LOAD 加载。 */
unsigned char prog_hello[] = {0x7f,0x45,0x4c,0x46, ...};  /* 共 prog_hello_len 字节 */
unsigned int prog_hello_len = 10520;
unsigned char prog_crash[] = {0x7f,0x45,0x4c,0x46, ...};
unsigned int prog_crash_len = 8192;
unsigned char prog_float[] = {0x7f,0x45,0x4c,0x46, ...};
unsigned int prog_float_len = 9016;
```

- 为什么嵌入而非从"文件系统"加载：P6 还没有 VFS（P8 才有），"跑真程序"的最短路径
  就是把编译好的镜像直接塞进内核二进制。`elf_load` 用 ELF 头里的
  `e_entry/e_phoff/e_phnum` 定位并加载，不需要知道数组总长。

### 6.8 `Makefile`：用户程序编译 + 嵌入 + 主内核链接

```make
CROSS  := aarch64-elf-
CC     := $(CROSS)gcc
AS     := $(CROSS)as
LD     := $(CROSS)gcc
OBJCOPY:= $(CROSS)objcopy
QEMU   := qemu-system-aarch64

    # 内核编译：保持 -mgeneral-regs-only（内核永不使用浮点/SIMD 寄存器）
CFLAGS  := -g -std=gnu99 -ffreestanding -O0 -Wall -Wextra -mgeneral-regs-only
ASFLAGS := -g
LDFLAGS := -g -T linker.ld -ffreestanding -nostdlib -lgcc

    # 用户程序编译：放开浮点（Phase 6 要求 EL0 能真正算浮点）
UCFLAGS := -g -std=gnu99 -ffreestanding -O0 -Wall -Wextra

TARGET_ELF := kernel.elf
TARGET_BIN := kernel.bin
OBJS := boot.o vectors.o sched.o uart.o kprintf.o dtb.o mm.o heap.o gic.o timer.o irq.o proc.o syscall.o elf.o user_elf.o kernel.o

    # 用户程序（编译为 ELF 后嵌入内核）
USER_PROGS := user/hello-args.elf user/crash.elf user/float.elf

all: $(TARGET_BIN)

    # 用户程序编译规则：crt0（_start）+ 各自的 C 源，链接到 0x400000。
    # -z max-page-size=4096：防止默认 64KB 页对齐在 ELF 里留大空洞
user/%.elf: user/%.c user/crt0.S user/geos.h user/user.ld
	$(CC) $(ASFLAGS) -c user/crt0.S -o user/crt0.o
	$(CC) $(UCFLAGS) -c $< -o user/$*.o
	$(LD) -T user/user.ld -z max-page-size=4096 -ffreestanding -nostdlib user/crt0.o user/$*.o -o $@ -lgcc

    # 嵌入数组：user_elf.c/h 由脚本生成（已提交，程序更新后自动再生成）
user_elf.c: $(USER_PROGS) tools/regen_user.py
	python3 tools/regen_user.py

regen-user: $(USER_PROGS)
	python3 tools/regen_user.py

$(TARGET_ELF): $(OBJS) linker.ld
	$(LD) $(LDFLAGS) -o $@ $(OBJS)

$(TARGET_BIN): $(TARGET_ELF)
	$(OBJCOPY) -O binary $< $@

%.o: %.c
	$(CC) $(CFLAGS) -c $< -o $@

%.o: %.S
	$(CC) $(ASFLAGS) -c $< -o $@

qemu: $(TARGET_BIN)
	$(QEMU) -M virt -cpu cortex-a53 -nographic -kernel $(TARGET_BIN)

qemugdb: $(TARGET_BIN)
	$(QEMU) -M virt -cpu cortex-a53 -nographic -kernel $(TARGET_BIN) -S -s

clean:
	rm -f $(OBJS) $(TARGET_ELF) $(TARGET_BIN) user/crt0.o user/hello-args.o user/crash.o user/float.o $(USER_PROGS)

.PHONY: all qemu qemugdb clean regen-user
```

### 6.9 `kernel.c kernel_main`：创建四个演示进程

```c
void kernel_main(unsigned long dtb) {
    kprintf("Hello GeOS Phase 6!\n");
    unsigned long b = 0, s = 0;
    if (dtb_get_memory(dtb, &b, &s) != 0) { b = 0x40000000; s = 128<<20; }
    mm_init(b, s);
    mmu_init();
    heap_init();
    gic_init();
    proc_init();

    /* 创建四个用户进程（演示用，PID 从 1 起）：
       - hello-args：init 进程，打印 argc/argv、测 brk/EFAULT/ENOSYS、fork、exec
       - crash：故意解引用 NULL，触发用户 fault → 被内核杀掉
       - float×2：两个不同种子的浮点任务，轮转验证 FP 现场不串 */
    static const char *hello_argv[] = {"hello-args", "boot", 0};
    static const char *crash_argv[]  = {"crash", 0};
    static const char *float1_argv[] = {"float", "1", 0};
    static const char *float2_argv[] = {"float", "2", 0};
    thread_create_user(prog_hello, prog_hello_len, hello_argv);
    thread_create_user(prog_crash, prog_crash_len, crash_argv);
    thread_create_user(prog_float, prog_float_len, float1_argv);
    thread_create_user(prog_float, prog_float_len, float2_argv);
    kprintf("user processes created\n");

    timer_init(100);
    irq_enable();
    kprintf("userland foundation ready\n");

    while (1) {
        __asm__ volatile("wfe");   /* 内核 idle */
    }
}
```

---

## 7. 编译与运行

### macOS / Linux
```bash
cd phase6
make                          # 自动编译用户程序 → 嵌入 → 链接内核
qemu-system-aarch64 -M virt -cpu cortex-a53 -nographic -kernel kernel.bin
# 修改用户程序后重新嵌入：
make regen-user && make
```

### Windows（PowerShell / CMD）
```powershell
cd phase6
mingw32-make                  # 或 nmaake，取决于装的 make
qemu-system-aarch64 -M virt -cpu cortex-a53 -nographic -kernel kernel.bin
# 修改用户程序后重新嵌入：
python tools/regen_user.py
mingw32-make
```

> 需要 PATH 里有：`aarch64-elf-gcc/as/ld/objcopy`、`python3`、`qemu-system-aarch64`。

---

## 8. 真实 QEMU 输出（非占位）

在 macOS（Apple Silicon）上用 `qemu-system-aarch64 -M virt -cpu cortex-a53 -nographic -kernel kernel.bin` 实测：

```
Hello GeOS Phase 6!
mm: RAM [0x40000000 - 0x48000000] size=128 MB
mm: kernel_end=0x402a0000 free_pages=32096
mmu: enabled (identity map RAM + UART)
heap: ready
elf: load vaddr=0x400000 filesz=2133 memsz=2133
elf: load vaddr=0x400000 filesz=393 memsz=393
elf: load vaddr=0x400000 filesz=1400 memsz=1400
elf: load vaddr=0x400000 filesz=1400 memsz=1400
user processes created
userland foundation ready
[init] hello-args: argc=2
  argv[0] = hello-args
  argv[1] = boot
[init] brk 0x420000 -> 0x421000
[init] heap write: Hi!
[init] bad-ptr write -> -14 (expect -14)
[init] unknown syscall -> -38 (expect -38)
[crash] pid 2 about to deref NULL...
!!! User fault PID=2 PC=0x400110 FAR=0x0 EC=0x24 !!!
!!! killing process 2, kernel keeps running
[float] pid 3 seed 1 acc0=2
[float] iter=3000000 acc~4
[float] iter=6000000 acc~7
[float] iter=9000000 acc~12
[float] iter=12000000 acc~18
[float] pid 4 seed 2 acc0=3
[float] iter=3000000 acc~6
[float] iter=6000000 acc~10
[float] iter=9000000 acc~15
[float] iter=12000000 acc~23
[child] forked, pid=5
[init] wait() -> pid 5, status 7
elf: load vaddr=0x400000 filesz=2133 memsz=2133
[init] hello-args: argc=2
  argv[0] = hello-args
  argv[1] = exec
[init] Active (after exec)
[init] Active (after exec)
[init] Active (after exec)
...
```

逐行对照：
- `argc=2 / argv[0]=hello-args / argv[1]=boot` → 2.4：thread_create_user 的初始栈带参。
- `brk 0x420000 -> 0x421000` + `heap write: Hi!` → 4.1：brk 增长与堆可写。
- `bad-ptr write -> -14` → 5.2：copy_from_user 的 -EFAULT。
- `unknown syscall -> -38` → 5.1：sys_call_table 越界 -ENOSYS。
- `User fault PID=2 ... EC=0x24` → 1.2：crash 被隔离，内核继续跑。
- `float ... acc0=2 / acc0=3` 且各自单调 → 3.1/3.2：CPACR 放行 + FP 现场不串。
- `wait() -> pid 5, status 7` → fork/wait 回归仍正常。
- 二次 `argc=2 / argv[1]=exec` → 2.3：execve 传参成功。
