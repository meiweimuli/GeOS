# GeOS Phase 10 详解：COW fork 与按需分页

> Phase 5 的 `fork` 把父进程每个用户页都 `alloc_page + 逐字节复制`；Phase 6/9 的缺页
> 路径只会"杀进程/发信号"。Phase 10 把内存子系统推进到真实内核的做法：
> **物理页引用计数 + 写时复制 fork + 缺页服务（COW/demand paging）**。
>
> 对应《操作系统》里：`struct page` 与引用计数、COW 原理、PTE 软件位、
> 缺页异常处理流程（"先服务，再终止"）、ELF 按需加载。

---

## 0. 与 phase9 的差异

| 维度 | phase9 | phase10（本阶段） | 原因 |
|------|--------|-------------------|------|
| 物理页管理 | 空闲链表，无元数据 | `struct page{refcount}` + `mem_map[]` | 共享页释放正确性 |
| `alloc_page/free_page` | 直接分配/归还 | alloc 置 refcount=1；free 断言 refcount==0；`get_page/put_page` | 引用计数贯穿映射 |
| fork | 逐页分配+复制内容 | 共享同一物理页（只读 + `PTE_COW`），写时再复制 | fork 变快、省内存 |
| 缺页路径 | 直接转 SIGSEGV | 先 `handle_page_fault` 服务（COW/demand），不能解决才走信号 | "缺页引擎" |
| ELF 加载 | 每页 alloc+拷贝（eager） | 只记录 `pending_page`，首访缺页才分配 | demand paging |
| 进程销毁 | `free_page` 所有用户页 | `put_page`：共享页最后引用消失才归还 | 防止误放他人页 |
| 内核写用户内存 | 直接写物理页 | `copy_to_user` 遇到 COW 页先 break | 内核写不能绕过 COW |
| 演示 | 信号 | 新增 cow-demo；内核打印 `[cow]/[pf]/[mm]` 统计 | 验证隔离与节省 |

> **本 phase 实踩的两个 bug**：
> ① `pte & ~0xFFF` 取物理地址会把 `PTE_COW`（bit55）带进 paddr → COW 复制读到野地址；
>    修复为 `PTE_ADDR(pte)`（只取 [47:12]）。
> ② `execve` 先 `free_user_pgdir(旧)` 再切 TTBR0：窗口内 TLB miss/中断会 walk 到已释放页
>    → 内核 prefetch abort。修复为**先切 TTBR0 再释放旧页表**。

---

## 1. 文件清单（`diff -rq phase9/ phase10/`，排除构建产物）

修改：
```
Makefile
elf.c
elf.h
kernel.c
mm.c
mm.h
proc.c
proc.h
tools/mkinitramfs.py
tools/regen_user.py
user/Makefile
```

新增：
```
user/cow-demo.c
```

生成（脚本见 §9）：
```
initramfs_data.c / initramfs_data.h
user_elf.c / user_elf.h
```

下面每个新增/修改的源文件都有对应讲解代码块。

---

## 2. `mm.h`：页元数据、PTE 软件位与缺页接口

```c
#define MAX_PHYS_PAGES 32768   /* 最多跟踪 128MB / 4KB 页 */

    /* 物理页元数据：每个物理页一个引用计数。
       alloc_page 返回 refcount=1；map_page 不改变计数（映射接管调用者的引用）；
       共享用 get_page +1；解除映射用 put_page -1，归零才真正 free_page。 */
struct page { int refcount; };

void get_page(unsigned long paddr);
void put_page(unsigned long paddr);
int  page_refcount(unsigned long paddr);

#define PTE_USER_RW (1UL<<6)  /* AP=01 EL0可读写 */
#define PTE_USER_RO (3UL<<6)  /* AP=11 EL0只读 */
#define PTE_COW     (1UL<<55) /* 软件位：fork 后共享页的写时复制标记 */

    /* 4KB 描述符的输出地址位是 [47:12]；不能用 ~0xFFF，
       否则会把 bit55 的 PTE_COW 等高位属性带进物理地址。 */
#define PTE_ADDR_MASK 0x0000FFFFFFFFF000UL
#define PTE_ADDR(pte) ((pte) & PTE_ADDR_MASK)

    /* 待按需加载的一页（ELF 段尚未分配物理页） */
struct pending_page {
    unsigned long vaddr;      /* 页虚拟基址 */
    unsigned long file_off;   /* 镜像内偏移 */
    unsigned int  copy_len;   /* 需从镜像拷贝的字节数 */
    unsigned int  dest_off;   /* 页内拷贝偏移 */
    int           used;       /* 1=已服务 */
};
#define MAX_PENDING_PAGES 64

int handle_page_fault(struct pt_regs *regs, unsigned long vaddr, int write);
int cow_break_page(unsigned long *pg_dir, unsigned long vaddr);
```

- **引用计数定律**：一个物理页被 N 个进程/映射引用，refcount 就是 N。
  任何新增映射 `get_page`，任何解除映射/销毁地址空间 `put_page`；
  只有 refcount 归零才 `free_page`（低层断言 refcount==0）。
- **位 55 的选择**：AArch64 4KB 页描述符的低 12 位是属性，高 4 位地址 [51:48] 以外
  还有若干保留/软件可用位；bit55 在页粒度下可用。关键是**取地址时必须只取 [47:12]**。
- `pending_page` 记录"哪一页、从镜像哪里拷多少、拷到页内哪里"；`dest_off` 处理
  非页对齐的 `p_vaddr`，`copy_len` 之后的字节保持 0（.bss 语义）。

---

## 3. `mm.c`：引用计数与页表释放

### 3.1 mem_map 与 get/put

```c
static struct page mem_map[MAX_PHYS_PAGES];
static unsigned long pfn_count = 0;

struct page *__pfn_to_page(unsigned long pfn) {
    if (pfn >= pfn_count) return 0;
    return &mem_map[pfn];
}
unsigned long __page_to_pfn(struct page *p) { return (unsigned long)(p - mem_map); }
unsigned long paddr_to_pfn(unsigned long paddr) {
    if (paddr < ram_base_g) return (unsigned long)-1;
    return (paddr - ram_base_g) / PAGE_SIZE;
}

void get_page(unsigned long paddr) {
    struct page *pg = paddr_to_page(paddr);
    if (pg) pg->refcount++;
}
void put_page(unsigned long paddr) {
    struct page *pg = paddr_to_page(paddr);
    if (!pg) return;
    if (pg->refcount <= 0) {                 /* 双重释放：报告，不破坏空闲链 */
        kprintf("mm: BUG put_page refcount=%d paddr=0x%x\n", pg->refcount, (int)paddr);
        return;
    }
    pg->refcount--;
    if (pg->refcount == 0) free_page(paddr);
}

unsigned long alloc_page(void) {
    /* ...从空闲链表摘一页并清零... */
    struct page *pg = paddr_to_page(p);
    if (pg) pg->refcount = 1;                /* 分配者持有 1 个引用 */
    return p;
}
void free_page(unsigned long paddr) {
    struct page *pg = paddr_to_page(paddr);
    if (pg && pg->refcount != 0) {           /* 低层契约：必须先 put 到 0 */
        kprintf("mm: BUG free_page refcount=%d paddr=0x%x\n", pg->refcount, (int)paddr);
        return;
    }
    /* ...压回空闲链表... */
}
```

- `mem_map` 下标是**相对 RAM 基址的 pfn**（不是全局物理页号），数组 32K 项覆盖 128MB。
- `alloc_page` 清零 + refcount=1；`free_page` 是低层操作，只允许在 refcount==0 时调用。
- 所有"释放一页"的业务路径都改调 `put_page`，这样共享页不会被提前归还。

### 3.2 页表释放：数据页 put、页表页 put

```c
void free_user_pgdir_tables(unsigned long *pg_dir) {
    unsigned long *l1 = (unsigned long *)(pg_dir[0] & ~0xFFFUL);
    if (l1) {
        unsigned long *l2 = (unsigned long *)(l1[0] & ~0xFFFUL);
        if (l2) {
            for (int i = 0; i < 512; i++)
                if ((l2[i] & 3) == 3) put_page(l2[i] & ~0xFFFUL);   /* L3 表页 */
            put_page((unsigned long)l2);
        }
        put_page((unsigned long)l1);
    }
    put_page((unsigned long)pg_dir);
}

void free_user_pgdir(unsigned long *pg_dir) {
    /* 先遍历用户页：每个 4KB 映射 put_page（共享页最后引用才归还） */
    /* ...遍历 l2→l3，对 (l3[j]&3)==3 的 PTE: put_page(PTE_ADDR(l3[j]))... */
    free_user_pgdir_tables(pg_dir);   /* 再释放页表页自身 */
}
```

- 页表页（L0/L1/L2/L3）本身也是 `alloc_page` 得来的，refcount=1，用 `put_page` 释放。
- `free_user_pgdir_tables` 单独抽出，供 **COW fork 回滚**使用：
  回滚时共享页已手工 `put`，只差页表页没释放，不能再次 `put` 数据页。

### 3.3 COW 破页与缺页服务

```c
int cow_break_page(unsigned long *pg_dir, unsigned long vaddr) {
    unsigned long *ptep = user_pte_ptr(pg_dir, vaddr & ~0xFFFUL);
    unsigned long pte = *ptep;
    if ((pte & 3) != 3 || !(pte & PTE_COW)) return -1;

    unsigned long old = PTE_ADDR(pte);       /* 关键：不能用 ~0xFFF（会带上 bit55） */
    unsigned long newp = alloc_page();
    if (!newp) return -2;
    for (int i = 0; i < PAGE_SIZE; i++)
        ((volatile unsigned char *)newp)[i] = ((volatile unsigned char *)old)[i];

    unsigned long keep = pte & 0xFFFUL & ~(3UL << 6);   /* AF/SH/AttrIdx，不含 AP */
    *ptep = (newp & ~0xFFFUL) | keep | PTE_USER_RW;     /* 可写、清 COW */
    put_page(old);                                      /* 放弃旧共享页的一个引用 */
    flush_user_tlb();
    return 0;
}

int handle_page_fault(struct pt_regs *regs, unsigned long vaddr, int write) {
    unsigned long pg = vaddr & ~0xFFFUL;
    unsigned long *ptep = user_pte_ptr(current->pg_dir, pg);

    if (ptep && (*ptep & 3) == 3) {
        if (write && (*ptep & PTE_COW)) {
            if (cow_break_page(current->pg_dir, pg) == 0) {
                kprintf("[pf] COW pid=%d va=0x%x\n", current->tid, (int)pg);
                return 1;                    /* 已解决：重放写指令 */
            }
        }
        return 0;                            /* 保护性只读：交信号 */
    }

    /* 无 PTE：查 demand paging 记录 */
    for (int i = 0; i < current->pending_count; i++) {
        struct pending_page *pp = &current->pending_pages[i];
        if (pp->used || pp->vaddr != pg) continue;
        unsigned long paddr = alloc_page();
        if (!paddr) return 0;
        if (pp->file_off + pp->copy_len > current->image_len) { put_page(paddr); return 0; }
        for (unsigned int k = 0; k < pp->copy_len; k++)
            ((volatile unsigned char *)paddr)[pp->dest_off + k] =
                current->image[pp->file_off + k];
        map_page(current->pg_dir, pg, paddr, PTE_USER_RW);
        pp->used = 1;
        flush_user_tlb();
        kprintf("[pf] demand pid=%d va=0x%x\n", current->tid, (int)pg);
        return 1;
    }
    return 0;                                /* 真正无法解析：交给 P9 信号 */
}
```

- **返回 1** 表示"缺页已解决"，调用方不推进 `pc`，`RESTORE_EL0` 会重放同一条指令。
- COW 破页后新 PTE 是 AP=01（RW），COW 位随赋值清除；旧共享页 `put_page`。
- demand 分配后按 `dest_off/copy_len` 从常驻镜像拷贝，其余字节保持 0（`alloc_page` 已清零）。
- 任何分配失败/记录越界都返回 0 —— "先服务，服务不了再终止"。

### 3.4 `copy_to_user`：内核写也必须尊重 COW

```c
int copy_to_user(void *usr, const void *src, unsigned long len) {
    if (!user_range_ok((unsigned long)usr, len, 1)) return -EFAULT;

    /* 内核直接写物理页会绕过 EL0 的只读 AP 位；
       因此先把范围内的 COW 页 break 成当前进程私有页。 */
    for (unsigned long a = (unsigned long)usr & ~0xFFFUL;
         a < (unsigned long)usr + len; a += PAGE_SIZE) {
        unsigned long *ptep = user_pte_ptr(current->pg_dir, a);
        if (ptep && (*ptep & 3) == 3 && (*ptep & PTE_COW)) {
            if (cow_break_page(current->pg_dir, a) != 0) return -EFAULT;
        }
    }
    /* ...逐字节写用户地址... */
}
```

- 典型场景：`fork` 后子进程收到信号，内核要把 `sigframe` 写到它的用户栈；
  该栈页与父进程 COW 共享，若不先 break，信号帧会写穿到父进程栈。
- `user_page_accessible(write=1)` 允许"AP=11 + PTE_COW"通过，因为随后会 break。

### 3.5 `free_range_pages` 与 `walk_user_pte`

```c
unsigned long walk_user_pte(unsigned long *pg_dir, unsigned long vaddr) {
    /* ...下钻 L0→L1→L2→L3... */
    if ((pte & 3) == 3) return PTE_ADDR(pte);   /* 只取物理地址位 [47:12] */
    return 0;
}

void free_range_pages(unsigned long *pg_dir, unsigned long start, unsigned long end) {
    for (unsigned long v = start; v < end; v += PAGE_SIZE) {
        unsigned long *ptep = user_pte_ptr(pg_dir, v);
        if (!ptep) continue;
        unsigned long pte = *ptep;
        if ((pte & 3) != 3) continue;
        put_page(PTE_ADDR(pte));                /* 共享页减引用 */
        *ptep = 0;
    }
}
```

- `brk` 收缩、exec 丢弃旧堆都走 `free_range_pages`；COW 页只减引用，不盲目 `free`。
- `walk_user_pte` 是 `copy_from_user`/`build_user_stack` 的定位函数，同样要修地址掩码。

---

## 4. `elf.c / elf.h`：只建 pending 记录，不分配页

```c
int elf_load(unsigned long *pg_dir, const unsigned char *elf_data,
             unsigned long data_len, unsigned long *entry,
             struct pending_page *pending, int max_pending, int *npending) {
    (void)pg_dir;                          /* 本阶段不建页表 */
    *npending = 0;
    /* ...校验 ELF 魔数、程序头表越界... */
    *entry = eh->e_entry;

    for (int i = 0; i < eh->e_phnum; i++) {
        if (ph[i].p_type != PT_LOAD) continue;
        unsigned long vaddr = ph[i].p_vaddr, memsz = ph[i].p_memsz;
        unsigned long filesz = ph[i].p_filesz, offset = ph[i].p_offset;
        if (offset > data_len || filesz > data_len - offset) return -1;

        for (unsigned long va = vaddr & ~0xFFFUL; va < vaddr + memsz; va += PAGE_SIZE) {
            unsigned long lo = (va > vaddr) ? va : vaddr;      /* 页内有效起点 */
            unsigned long hi = va + PAGE_SIZE;
            if (hi > vaddr + memsz) hi = vaddr + memsz;
            unsigned long fhi = vaddr + filesz;
            if (hi > fhi) hi = fhi;                            /* hi 之后是 .bss 零区 */
            if (hi < lo) hi = lo;

            pending[*npending].vaddr    = va;
            pending[*npending].file_off = offset + (lo - vaddr);
            pending[*npending].copy_len = (unsigned int)(hi - lo);
            pending[*npending].dest_off = (unsigned int)(lo - va);
            pending[*npending].used     = 0;
            (*npending)++;
        }
        kprintf("elf: pending vaddr=0x%x filesz=%d memsz=%d\n", ...);
    }
    return 0;
}
```

- 加载阶段**不触碰物理页分配器**；`thread_create_user/sys_execve` 只拿到入口和记录。
- `dest_off` 解决非页对齐 `p_vaddr`；`copy_len` 之后的字节留给缺页服务保持 0。
- 同一页被多个段覆盖时跳过重复（教学程序只有一个 PT_LOAD）。

---

## 5. `proc.h / proc.c`：COW fork 与生命周期

### 5.1 task_struct 新增 demand 记录

```c
struct task_struct {
    /* ... */
    struct sigaction sigact[NSIG];
    /* Phase 10：demand paging 的待加载页记录 */
    struct pending_page pending_pages[MAX_PENDING_PAGES];
    int pending_count;
    const unsigned char *image;      /* 当前程序镜像（常驻，不复制） */
    unsigned long image_len;
};
```

- 记录随进程 fork 复制（指向同一常驻镜像）、随 exec 重建、随进程销毁自然消失
  （数组就在 task_struct 里，无额外分配）。
- `fp_ctx` 仍在偏移 0xa0，`sched.S` 不受影响。

### 5.2 fork = 共享只读页 + COW

```c
static int copy_user_pages(unsigned long *dst_pgdir,
                           unsigned long copied[][2], int *ncopied) {
    /* ...遍历父进程 L1[0]→L2→L3... */
    for (...) {
        unsigned long pte = l3[l3i];
        if ((pte & 3) != 3) continue;
        unsigned long paddr = PTE_ADDR(pte);
        unsigned long vaddr = (l2i << 21) | (l3i << 12);
        int writable = (((pte >> 6) & 3) == 1);        /* AP=01 EL0 可写 */

        unsigned long child_flags;
        if (writable) {
            /* 父页降为只读 + COW；谁先写谁触发私有复制 */
            l3[l3i] = (pte & ~(3UL << 6)) | PTE_USER_RO | PTE_COW;
            child_flags = PTE_USER_RO | PTE_COW;
        } else {
            child_flags = (pte & 0xFFFUL) & ~PTE_COW;  /* 只读页直接共享 */
        }

        get_page(paddr);                                /* 引用 +1 */
        map_page(dst_pgdir, vaddr, paddr, child_flags);
        copied[*ncopied][0] = vaddr;
        copied[*ncopied][1] = paddr;
        (*ncopied)++;
    }
    return 0;
}
```

- 只对**可写页**做 COW；`.text/.rodata` 原本只读，直接共享只读即可。
- 父进程 PTE 在 fork 时就被改为 RO+COW（不是等写时再改），随后刷 TLB。
- `copied[][]` 记录 (vaddr,paddr) 用于失败回滚。

```c
    /* sys_fork 中： */
    unsigned long copied[64][2];
    int ncopied = 0;
    if (copy_user_pages(pgdir, copied, &ncopied) != 0) {
        for (int i = 0; i < ncopied; i++) put_page(copied[i][1]);  /* 回滚引用 */
        free_user_pgdir_tables(pgdir);                             /* 只释放页表 */
        put_page(kstack); put_page(fp);
        return -1;
    }
    __asm__ volatile("tlbi vmalle1; dsb sy; isb");   /* 父进程新只读映射生效 */
    kprintf("[cow] fork pid=%d: shared %d pages (eager fork would copy %d), free_pages=%d\n",
            current->tid, ncopied, ncopied, (int)mm_free_pages());
```

- **回滚不能调用 `free_user_pgdir`**：那样会对已共享页再次 put（双重释放）。
  正确顺序：先逐页 `put_page`，再只释放子页表。
- `free_pages` 对比体现节省：COW fork 只花 kstack/fp/页表页，不花 N 个数据页。

### 5.3 exec：先切页表，再释放旧的

```c
    /* 3) 新页表/新栈/临时 pending ... */
    struct pending_page *tmp = kmalloc(sizeof(struct pending_page) * MAX_PENDING_PAGES);
    elf_load(new_pgdir, newprog, new_len, &entry, tmp, MAX_PENDING_PAGES, &npend);
    unsigned long sp = build_user_stack(new_pgdir, kargv, kenvp);

    /* 4) 顺序关键：先把 TTBR0 切到新页表，再释放旧页表 */
    unsigned long *old_pgdir = current->pg_dir;
    current->pg_dir = new_pgdir;
    __asm__ volatile("msr ttbr0_el1, %0; isb" :: "r"(new_pgdir));
    __asm__ volatile("tlbi vmalle1; dsb sy; isb");
    free_user_pgdir(old_pgdir);

    current->pending_count = npend;
    for (int i = 0; i < npend; i++) current->pending_pages[i] = tmp[i];
    current->image = newprog;
    current->image_len = new_len;
    kfree(tmp);
```

- 临时 pending 放 kmalloc：任何失败点都不会破坏旧程序的记录/镜像。
- **先切 TTBR0 再 free 旧页表**：否则窗口内发生 TLB miss/中断会 walk 到已释放的
  L0，直接内核 prefetch abort（本 phase 实踩）。
- exec 后 `signal_task_exec` 复位 handler；`pending` 全新记录，首条取指就会 demand fault。

### 5.4 销毁：put_page 而不是 free_page

```c
void reap_task(struct task_struct *t) {
    vfs_fd_close_all(t->fd);
    if (t->kstack) put_page(t->kstack);
    if (t->pg_dir) free_user_pgdir(t->pg_dir);   /* 内部对所有用户页 put_page */
    if (t->fp_ctx) put_page(t->fp_ctx);
    t->kstack = 0; t->pg_dir = 0; t->fp_ctx = 0;
    t->state = TASK_FREE;
    kprintf("[mm] reap tid=%d free_pages=%d\n", t->tid, (int)mm_free_pages());
}
```

- kstack/fp 不在用户页表里，单独 `put_page`；用户页由 `free_user_pgdir` 统一处理。
- 打印 free_pages 便于观察"父子先后退出，共享页在最后一个引用释放时才归还"。

---

## 6. `kernel.c`：缺页先服务，再信号

```c
    if (from_el0 && (ec == 0x20 || ec == 0x21 || ec == 0x24 || ec == 0x25)) {
        /* ESR.ISS.WnR = bit6（数据 abort 才有效） */
        int write = ((ec == 0x24 || ec == 0x25) && (esr & (1UL << 6))) ? 1 : 0;

        if (handle_page_fault(regs, far, write)) return;   /* 解决：重放指令 */

        /* 不能解决：沿用 P9 的 SIGSEGV/终止路径 */
        kprintf("!!! User fault PID=%d ... -> signal %d\n", current->tid, ..., SIGSEGV);
        signal_mark_fault(current, SIGSEGV);
        signal_raise(current, SIGSEGV);
        return;
    }
```

- 指令取指缺页（EC=0x21）也进同一入口：`write=0`，查 pending 记录后分配。
- 服务成功时**不推进 pc**，返回后 `RESTORE_EL0` 重新执行同一条指令。
- 无法服务（坏地址、无 pending、非 COW 只读）才转信号；无 handler 时 `signal 11` 终止。

---

## 7. `Makefile`：新增源文件与构建

```make
OBJS := boot.o vectors.o sched.o uart.o kprintf.o dtb.o mm.o heap.o gic.o timer.o irq.o \
        proc.o syscall.o elf.o vfs.o initramfs.o initramfs_data.o signal.o user_elf.o kernel.o

USER_PROGS := ... user/handler-sigsegv.elf user/kill-demo.elf user/mask-demo.elf user/cow-demo.elf
```

- 内核没有新增 `.c`（改动都在既有 mm/proc/elf/kernel），所以 OBJS 不变；
  只把 cow-demo 加进用户程序列表，归档/嵌入脚本随之更新。

---

## 8. `tools/*` 与 `user/Makefile`

```python
# tools/mkinitramfs.py：归档程序列表
    ("handler-sigsegv", "user/handler-sigsegv.elf"),
    ("kill-demo", "user/kill-demo.elf"),
    ("mask-demo", "user/mask-demo.elf"),
    ("cow-demo",  "user/cow-demo.elf"),
```

```python
# tools/regen_user.py：回退数组条目
    ("mask_demo",   "user/mask-demo.elf",   "mask-demo"),
    ("cow_demo",    "user/cow-demo.elf",    "cow-demo"),
```

```make
# user/Makefile
PROGS := ... handler-sigsegv.elf kill-demo.elf mask-demo.elf cow-demo.elf
```

- 只加演示程序；libmini 不需要新系统调用（统计由内核日志打印）。
- 归档/回退数组两套来源都同步，保证 initramfs 缺失时仍能启动。

---

## 9. `user/cow-demo.c`：验证隔离

```c
static volatile int shared_val = 123;   /* .data 页，fork 后 COW 共享 */

int main(int argc, char *argv[]) {
    printf("[cow-demo] pid=%d before fork: shared_val=%d\n", getpid(), shared_val);

    long pid = fork();
    if (pid == 0) {
        child_seen = shared_val;              /* 只读：不触发 COW */
        printf("[cow-demo] child read shared_val=%d\n", child_seen);
        shared_val = 222;                     /* 写：触发 COW，拿私有页 */
        printf("[cow-demo] child wrote shared_val=%d\n", shared_val);
        for (volatile long i = 0; i < 2000000; i++) {}
        printf("[cow-demo] child recheck shared_val=%d (expect 222)\n", shared_val);
        exit(0);
    }

    shared_val = 111;                         /* 父进程写：自己的 COW */
    int st = 0; wait(&st);
    printf("[cow-demo] parent after child exit shared_val=%d (expect 111)\n", shared_val);
}
```

- 顺序：先只读（不 fault）→ 各自写（各自 break COW）→ 子退出 → 父复查。
- 内核日志 `[cow] fork ... shared 3 pages`、`[pf] COW ...` 与演示输出互相印证。
- 若 COW 失效，父/子会看到对方的值（222/111 串），演示输出会直接暴露。

---

## 10. 编译与运行

### Windows (PowerShell / CMD)
```powershell
# 在 phase10 目录
make
qemu-system-aarch64 -M virt -cpu cortex-a53 -nographic -kernel kernel.bin
```

### macOS / Linux
```bash
# 在 phase10 目录
make
qemu-system-aarch64 -M virt -cpu cortex-a53 -nographic -kernel kernel.bin &
QPID=$!; sleep 13; kill $QPID
```

单独重建：
```bash
make -C user
make regen-initramfs
make
```

调试：
```bash
make qemugdb          # QEMU 停住，GDB stub :1234
```

---

## 11. 真实 QEMU 输出（`make && qemu`，节选）

```
Hello GeOS Phase 10!
mm: RAM [0x40000000 - 0x48000000] size=128 MB
mm: kernel_end=0x40356000 free_pages=31914
...
elf: pending vaddr=0x400000 filesz=5563 memsz=5572
...
[pf] demand pid=1 va=0x400000 (demand_faults=1)
[pf] demand pid=1 va=0x401000 (demand_faults=2)
hello: argc=2
...
!!! User fault PID=6 ... -> signal 11
!!! signal 11: terminating PID 6
[handler-sigsegv] caught signal 11 (hit 1), resuming
[handler-sigsegv] resumed after fault, hits=1
...
[cow] fork pid=2: shared 3 pages (eager fork would copy 3), free_pages=31819
[pf] COW pid=2 va=0x410000 (cow_faults=1)
...
[cow-demo] pid=12 before fork: shared_val=123
[cow] fork pid=12: shared 3 pages (eager fork would copy 3), free_pages=31785
[pf] COW pid=12 va=0x410000 (cow_faults=3)
[pf] COW pid=12 va=0x401000 (cow_faults=4)
[cow-demo] parent wrote shared_val=111
[pf] COW pid=15 va=0x410000 (cow_faults=7)
[pf] COW pid=15 va=0x401000 (cow_faults=8)
[cow-demo] child pid=15 read shared_val=123
[cow-demo] child wrote shared_val=222
[cow-demo] child recheck shared_val=222 (expect 222)
[mm] reap tid=13 free_pages=31799
[mm] reap tid=15 free_pages=31807
[cow-demo] parent after child exit shared_val=111 (expect 111)
[mm] reap tid=14 free_pages=31814
[cow-demo] parent alive pid=12 shared_val=111
```

对照验收：
- `[pf] demand` 出现在每个程序首访代码页（任务 4.1/4.2）；
- `elf: pending ...` 后没有立即分配页，首访才 fault；
- `[cow] fork ... shared 3 pages`：fork 不再复制内容（任务 2.1）；
- `[pf] COW pid=12 va=0x401000`：父/子写 .data 页各自 break（任务 3.1）；
- `child recheck 222` / `parent ... 111`：隔离正确（任务 5.1）；
- `[mm] reap ... free_pages=...` 随进程退出上升：共享页最后引用释放才归还（任务 2.3）；
- `crash` 无 handler 仍 `signal 11` 终止（任务 3.2）；
- 全程无 `BUG free_page/put_page`，无内核 `Exception`。

---

## 12. 已知限制

- 只对用户页做 COW；内核页不参与。
- L3 页表仍 eager 分配（数据页才 lazy）；没有 VMA/mmap/swap。
- `pending_pages` 上限 64 页/进程；演示程序足够，大程序需扩容或改动态结构。
- COW 破页用 `tlbi vmalle1`（整 TLB 刷新），教学优先；真实内核按 VA 刷。
- SIGSEGV 恢复仍用 P9 的"跳过故障指令"简化；未实现 `mprotect`/`userfaultfd`。
- 引用计数用 int，未做 SMP 原子（P11 会补自旋锁/原子操作）。
