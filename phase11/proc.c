    /* proc.c — 进程管理（fork/execve/wait + 用户态地基：杀进程/brk/FP 现场） */
#include "proc.h"
#include "mm.h"
#include "pt_regs.h"
#include "kprintf.h"
#include "elf.h"
#include "user_elf.h"
#include "irq.h"
#include "syscall.h"
#include "heap.h"
#include "spinlock.h"

#define MAX_TASKS 24
static struct task_struct tasks[MAX_TASKS];
struct task_struct *percpu_current[NCPU];
static int next_tid = 1;

    /* Phase 11：调度器全局锁 + 每核就绪队列 + 每核 idle 任务。
       锁序约定：sched_lock → rq.lock →（任务内 mm/heap/kprintf 锁）。
       关中断（irqsave）保证持锁期间不会被本核中断重入。 */
static spinlock_t sched_lock = SPINLOCK_INIT;
struct rq {
    spinlock_t lock;
    struct task_struct *q[MAX_TASKS];
    int len;
};
static struct rq runq[NCPU];
static struct task_struct idle_tasks[NCPU];
static spinlock_t zombieq_lock = SPINLOCK_INIT;

    /* idle 任务用负 tid 标记，调度器不会把它放回就绪队列 */
static int task_is_idle(struct task_struct *t) { return t && t->tid < 0; }

static void rq_push_locked(int cpu, struct task_struct *t) {
    struct rq *r = &runq[cpu];
    spin_lock(&r->lock);
    if (r->len < MAX_TASKS) {
        t->state = TASK_RUNNABLE;
        r->q[r->len++] = t;
    }
    spin_unlock(&r->lock);
}

static struct task_struct *rq_pop_locked(int cpu) {
    struct rq *r = &runq[cpu];
    struct task_struct *t = 0;
    spin_lock(&r->lock);
    while (r->len > 0) {
        t = r->q[0];
        for (int i = 1; i < r->len; i++) r->q[i - 1] = r->q[i];
        r->len--;
        if (t->state == TASK_RUNNABLE) break;   /* 跳过已被杀/退出但仍留在队列里的 */
        t = 0;
    }
    spin_unlock(&r->lock);
    return t;
}

    /* 空核从其它核偷一个任务（简单负载均衡） */
static struct task_struct *steal_locked(int cpu) {
    for (int c = 0; c < NCPU; c++) {
        if (c == cpu) continue;
        struct task_struct *t = rq_pop_locked(c);
        if (t) return t;
    }
    return 0;
}

    /* 入队到指定核；跨核时发 SGI 0 让对方立即重新调度 */
void sched_enqueue(int cpu, struct task_struct *t) {
    if (cpu < 0 || cpu >= NCPU) cpu = 0;
    unsigned long flags;
    spin_lock_irqsave(&sched_lock, flags);
    rq_push_locked(cpu, t);
    spin_unlock_irqrestore(&sched_lock, flags);
    if (cpu != this_cpu_id()) smp_kick_cpu(cpu);
}

extern void thread_start(void);
extern void ret_from_fork(void);
void thread_entry_wrapper(void (*fn)(void));
extern unsigned long *create_user_pgdir(void);
extern void map_page(unsigned long *pg_dir, unsigned long vaddr, unsigned long paddr, unsigned long flags);

    /* 编译期校验：fp_ctx 在 task_struct 中的偏移必须等于 sched.S 里写死的 160。
      若结构体字段顺序变化导致偏移改变，这里会编译失败，提醒同步改 sched.S。 */
typedef char fp_ctx_offset_ok[
    ((unsigned long)__builtin_offsetof(struct task_struct, fp_ctx) == 160) ? 1 : -1];

    /* 待回收的退出栈页链表：thread_exit 切走前记录，由下一位获得 CPU 者在切换完成后回收。
      （内核线程 thread_start 路径用；用户线程的杀进程走下面的 zombie_q 延迟队列） */
static unsigned long zombie_stacks = 0;

void reap_zombie_stack(void) {
    while (zombie_stacks) {
        unsigned long s = zombie_stacks;
        zombie_stacks = *(unsigned long *)s;
        put_page(s);
    }
}

    /* 杀进程延迟回收队列：
       kill_current_process 不能当场释放"正在运行的 kstack / 正在使用的页表"——
       free_page 会往被释放页首写 free 链表指针，若那页正是当前内核栈或 TTBR0 仍指向的
       L0 页表，就踩坏了正在执行/翻译的页，任何 alloc 或 TLB miss 都会炸。
       所以只登记、切走；等 schedule() 切到别的任务后（在别人栈上）再统一回收。
       最多 MAX_TASKS 个任务，每个只登记一次，队列定长 8 足够。 */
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
    unsigned long flags;
    spin_lock_irqsave(&zombieq_lock, flags);
    if (zombie_q_n >= MAX_ZOMBIE_Q) {          /* 防御：理论上不会满 */
        spin_unlock_irqrestore(&zombieq_lock, flags);
        return;
    }
    struct zombie_q_entry *e = &zombie_q[zombie_q_n++];
    e->t = t;
    e->kstack = t->kstack;
    e->pg_dir = (unsigned long)t->pg_dir;
    e->fp_ctx = t->fp_ctx;
    t->kstack = 0; t->pg_dir = 0; t->fp_ctx = 0;
    spin_unlock_irqrestore(&zombieq_lock, flags);
}

    /* 由 schedule() 在 cpu_switch_to 之后调用：此时已运行在被调度者的栈/页表上，
       可以安全释放队列里所有被杀任务的资源，并把槽位置回 FREE。 */
void reap_pending_zombies(void) {
    unsigned long flags;
    spin_lock_irqsave(&zombieq_lock, flags);
    while (zombie_q_n) {
        struct zombie_q_entry *e = &zombie_q[0];
        if (e->kstack) put_page(e->kstack);
        if (e->pg_dir) free_user_pgdir((unsigned long *)e->pg_dir);
        if (e->fp_ctx) put_page(e->fp_ctx);
        e->t->state = TASK_FREE;   /* 槽位可复用（此前保持 KILLED，不会被抢先重用） */
        for (int i = 1; i < zombie_q_n; i++) zombie_q[i - 1] = zombie_q[i];
        zombie_q_n--;
    }
    spin_unlock_irqrestore(&zombieq_lock, flags);
}

    /* 内核页表（供调度切换回内核线程时使用） */
extern unsigned long pg_l0[512];
static unsigned long *kernel_pgdir = 0;

void proc_init(void) {
    for (int i = 0; i < MAX_TASKS; i++) tasks[i].state = TASK_FREE;
    tasks[0].state = TASK_RUNNING;
    tasks[0].tid = 0;
    tasks[0].parent_tid = -1;
    tasks[0].kstack = 0;
    tasks[0].pg_dir = 0;
    tasks[0].fp_ctx = 0;
    signal_task_init(&tasks[0]);

    for (int c = 0; c < NCPU; c++) {
        runq[c].len = 0;
        /* 次核 idle 任务：tid 为负；栈用 smp.c 的静态每核栈；初始 PC 指向 idle 循环 */
        idle_tasks[c].state = TASK_RUNNING;
        idle_tasks[c].tid = -1 - c;
        idle_tasks[c].parent_tid = -1;
        idle_tasks[c].pg_dir = 0;
        idle_tasks[c].fp_ctx = 0;
        idle_tasks[c].kstack = smp_stack_top(c);
        idle_tasks[c].cpu_context.sp = smp_stack_top(c);
        idle_tasks[c].cpu_context.pc = (unsigned long)smp_idle_loop;
        signal_task_init(&idle_tasks[c]);
        percpu_current[c] = (c == 0) ? &tasks[0] : &idle_tasks[c];
    }
    __asm__ volatile("mov %0, sp" : "=r"(tasks[0].cpu_context.sp));
    kernel_pgdir = pg_l0;
}

    /* 次核上线：把本核 current 指向 idle 任务（之后由 IRQ 驱动调度） */
void proc_cpu_online(int cpu) {
    if (cpu <= 0 || cpu >= NCPU) return;
    idle_tasks[cpu].state = TASK_RUNNING;
    percpu_current[cpu] = &idle_tasks[cpu];
}

    /* ret_from_fork 用：返回本核 current（替代旧的全局 current 符号） */
struct task_struct *smp_current(void) {
    int cpu = this_cpu_id();
    if (cpu < 0 || cpu >= NCPU) cpu = 0;
    return percpu_current[cpu];
}

    /* 按 tid 查找存活任务：kill(pid, sig) 用；FREE/KILLED 的槽位不可命中 */
struct task_struct *proc_find(int tid) {
    unsigned long flags;
    struct task_struct *ret = 0;
    spin_lock_irqsave(&sched_lock, flags);
    for (int i = 0; i < MAX_TASKS; i++) {
        if (tasks[i].state == TASK_FREE) continue;
        if (tasks[i].tid == tid) { ret = &tasks[i]; break; }
    }
    spin_unlock_irqrestore(&sched_lock, flags);
    return ret;
}

    /* 内核线程（EL1，不使用 FP，fp_ctx=0） */
int thread_create(void (*fn)(void)) {
    int id = -1;
    for (int i = 1; i < MAX_TASKS; i++) if (tasks[i].state == TASK_FREE) { id = i; break; }
    if (id < 0) return -1;
    unsigned long kstack = alloc_page();
    if (!kstack) return -1;
    struct task_struct *t = &tasks[id];
    t->tid = next_tid++; t->parent_tid = current->tid;
    t->kstack = kstack; t->ustack = 0; t->pg_dir = 0;
    t->fp_ctx = 0;
    signal_task_init(t);
    unsigned long sp_top = kstack + 4096; sp_top &= ~15UL;
    t->cpu_context.sp = sp_top;
    t->cpu_context.pc = (unsigned long)thread_start;
    t->cpu_context.x19 = (unsigned long)fn;
    /* 多核演示：内核线程按 tid 轮转分配到 online 核，保证跨核并发 */
    int cpu = (smp_cpu_count() > 1) ? (int)(t->tid % smp_cpu_count()) : this_cpu_id();
    sched_enqueue(cpu, t);
    return t->tid;
}

    /* 字符串比较（不依赖 libc，供 execve 按名字查嵌入镜像） */
static int str_eq(const char *a, const char *b) {
    while (*a && *b) { if (*a != *b) return 0; a++; b++; }
    return *a == *b;
}

    /* 从嵌入的 ELF 程序数组中按名字找到镜像（initramfs 不可用时的引导回退）。
      Phase 8：执行路径通常是 "/bin/hello"，这里取最后一段做名字匹配。 */
static const unsigned char *find_prog(const char *name, unsigned int *len_out) {
    if (!name) { *len_out = prog_hello_len; return prog_hello; }
    const char *base = name;
    for (const char *p = name; *p; p++) if (*p == '/') base = p + 1;

    if (str_eq(base, "hello"))       { *len_out = prog_hello_len; return prog_hello; }
    if (str_eq(base, "args"))        { *len_out = prog_args_len; return prog_args; }
    if (str_eq(base, "cat"))         { *len_out = prog_cat_len; return prog_cat; }
    if (str_eq(base, "ls"))          { *len_out = prog_ls_len; return prog_ls; }
    if (str_eq(base, "exec"))        { *len_out = prog_exec_len; return prog_exec; }
    if (str_eq(base, "malloc-test") ||
        str_eq(base, "malloc_test")) { *len_out = prog_malloc_test_len; return prog_malloc_test; }
    if (str_eq(base, "crash"))       { *len_out = prog_crash_len; return prog_crash; }
    if (str_eq(base, "float"))       { *len_out = prog_float_len; return prog_float; }
    if (str_eq(base, "handler-sigsegv")) { *len_out = prog_handler_segv_len; return prog_handler_segv; }
    if (str_eq(base, "kill-demo"))   { *len_out = prog_kill_demo_len; return prog_kill_demo; }
    if (str_eq(base, "mask-demo"))   { *len_out = prog_mask_demo_len; return prog_mask_demo; }
    return 0;
}

    /* 用户线程（EL0，带独立页表、用户栈与 FP 现场）：
      prog 为嵌入的 ELF 镜像，argv 为内核侧参数字符串数组（构造进初始用户栈） */
int thread_create_user(const unsigned char *prog, unsigned int prog_len,
                       const char **argv) {
    int id = -1;
    for (int i = 1; i < MAX_TASKS; i++) if (tasks[i].state == TASK_FREE) { id = i; break; }
    if (id < 0) return -1;
    unsigned long kstack = alloc_page();
    unsigned long ustack = alloc_page();
    unsigned long fp = alloc_page();          /* 浮点上下文页（4KB/线程） */
    unsigned long *pgdir = create_user_pgdir();
    if (!kstack || !ustack || !fp || !pgdir) {
        if (kstack) put_page(kstack);
        if (ustack) put_page(ustack);
        if (fp) put_page(fp);
        if (pgdir) free_user_pgdir(pgdir);
        return -1;
    }
    /* 映射用户栈页到 0x410000（EL0 RW），栈内容稍后由 build_user_stack 写入。
       map_page 接管 ustack 的引用（不再单独 put）。 */
    map_page(pgdir, USER_STACK_BASE, ustack, PTE_USER_RW);

    struct task_struct *t = &tasks[id];

    /* Phase 10：只记录 PT_LOAD 页，不分配物理页；首访缺页时按需填充 */
    unsigned long entry = 0;
    if (elf_load(pgdir, prog, prog_len, &entry,
                 t->pending_pages, MAX_PENDING_PAGES, &t->pending_count) != 0 || !entry) {
        put_page(kstack); put_page(fp);
        free_user_pgdir(pgdir);               /* 连带 put 已映射的 ustack */
        return -1;
    }
    t->image = prog;
    t->image_len = prog_len;

    /* 按 AAPCS64 构造初始用户栈，得到 16 字节对齐的初始 sp */
    unsigned long sp = build_user_stack(pgdir, argv, 0);
    if (!sp) {
        put_page(kstack); put_page(fp);
        free_user_pgdir(pgdir);
        return -1;
    }

    t->tid = next_tid++; t->parent_tid = current->tid;
    t->kstack = kstack; t->ustack = ustack; t->pg_dir = pgdir;
    t->brk_start = USER_HEAP_BASE; t->brk = USER_HEAP_BASE;  /* 堆从 0x420000 起 */
    t->fp_ctx = fp;                    /* 新线程 FP 现场默认清零（fpcr/fpsr 亦为 0） */
    vfs_fd_init(t->fd);                /* fd0/1/2 指向 console，其余为空 */
    signal_task_init(t);               /* pending=0、mask=0、handler 全默认 */
    struct pt_regs *regs = (struct pt_regs *)(kstack + 4096 - sizeof(struct pt_regs));
    for (int i = 0; i < 31; i++) regs->x[i] = 0;
    regs->sp = sp;                     /* 用户 _start 从 sp 读 argc */
    regs->pc = entry;                  /* 程序入口 */
    regs->pstate = 0;                  /* EL0t */
    t->cpu_context.sp = (unsigned long)regs;
    t->cpu_context.pc = (unsigned long)ret_from_fork;
    sched_enqueue(this_cpu_id(), t);
    return t->tid;
}

void thread_entry_wrapper(void (*fn)(void)) { fn(); thread_exit(); }

    /* 按路径创建用户进程：优先从 initramfs 取 ELF 字节；归档缺失/无此文件时
       回退到嵌入数组（P7 的引导兜底），保证"无 initramfs 也能跑"。 */
int thread_create_user_path(const char *path, const char **argv) {
    unsigned int len = 0;
    const unsigned char *prog = 0;

    const struct fs_entry *e = initramfs_lookup(path);
    if (e) { prog = e->data; len = e->len; }
    else   { prog = find_prog(path, &len); }
    if (!prog) return -1;
    return thread_create_user(prog, len, argv);
}

    /* 把进程置为 ZOMBIE 并把其子进程收养给 PID 1（孤儿收养）。
      线程退出（thread_exit）与用户 fault 杀进程（kill_current_process）共用。 */
static void exit_process(struct task_struct *t, int code) {
    unsigned long flags;
    spin_lock_irqsave(&sched_lock, flags);
    t->exit_code = code;
    t->state = TASK_ZOMBIE;
    for (int i = 0; i < MAX_TASKS; i++)
        if (tasks[i].parent_tid == t->tid) tasks[i].parent_tid = 1;
    spin_unlock_irqrestore(&sched_lock, flags);
}

    /* 共享回收辅助：释放 task 的 kstack/pg_dir/fp_ctx 并把槽位置为 FREE。
       sys_wait 收割 ZOMBIE 子进程走这里；被杀进程（TASK_KILLED）的资源已移交
       zombie_q 延迟队列，reap_task 对其是空操作（字段已被清零），不会二次释放。 */
void reap_task(struct task_struct *t) {
    vfs_fd_close_all(t->fd);           /* 先关 fd（含 console 槽），再回收栈/页表 */
    if (t->kstack) put_page(t->kstack);
    if (t->pg_dir) free_user_pgdir(t->pg_dir);
    if (t->fp_ctx) put_page(t->fp_ctx);
    t->kstack = 0; t->pg_dir = 0; t->fp_ctx = 0;
    t->state = TASK_FREE;
    kprintf("[mm] reap tid=%d free_pages=%d\n", t->tid, (int)mm_free_pages());
}

void thread_exit(void) {
    exit_process(current, current->exit_code);
    /* 资源由父进程 sys_wait 通过 reap_task 收割，此处仅切走（不会 free 正在运行的栈） */
    irq_disable();
    schedule();
    while (1) {}
}

    /* 用户态同步 fault 的杀进程入口：
      打印 PID/PC/FAR/EC → 置 ZOMBIE+收养孤儿 → 登记延迟回收 → 调度走。
      Bug 修复：不在此刻释放运行中的栈/页表（free 会踩坏正执行的栈与 TTBR0 指向的
      L0），而是把资源移交 zombie_q，由 schedule() 切到别的任务后（reap_pending_zombies）
      在安全上下文里统一回收。 */
    /* 信号默认终止 / 不可捕获信号：打印 signal N，然后复用 P6 的"延迟回收+调度"路径。
       为什么不能当场 free：当前仍在被杀进程的内核栈/页表上执行，见上方注释。 */
void proc_terminate_with_signal(struct pt_regs *regs, int signum) {
    (void)regs;
    kprintf("!!! signal %d: terminating PID %d\n", signum, current->tid);
    exit_process(current, 128 + signum);   /* 教学：以"128+信号"风格记录死因 */
    current->state = TASK_KILLED;          /* wait 跳过该状态，仅由延迟队列置回 FREE */
    vfs_fd_close_all(current->fd);         /* 关闭该进程所有 fd */
    queue_zombie_for_reap(current);        /* 资源移交队列，字段清零防二次释放 */
    irq_disable();
    schedule();
    while (1) {}
}

void kill_current_process(struct pt_regs *regs, unsigned long ec, unsigned long far) {
    kprintf("!!! User fault PID=%d PC=0x%x FAR=0x%x EC=0x%x !!!\n",
            current->tid, (int)regs->pc, (int)far, (int)ec);
    proc_terminate_with_signal(regs, SIGSEGV);   /* 统一走信号终止路径 */
}

    /* Phase 10：fork 不再复制页内容，而是 COW 共享：
       - 父进程可写页 → 改成只读 + PTE_COW，子进程映射同一物理页（引用 +1）；
       - 原本只读的页（.text/.rodata）→ 直接共享只读，无需 COW。
       copied[][] 记录 (vaddr,paddr)，供失败时 put_page 回滚。
       返回 -1 时调用方负责回滚已共享的页与页表。 */
static int copy_user_pages(unsigned long *dst_pgdir,
                           unsigned long copied[][2], int *ncopied) {
    *ncopied = 0;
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
            unsigned long pte = l3[l3i];
            if ((pte & 3) != 3) continue;      /* 未映射页跳过 */

            unsigned long paddr = PTE_ADDR(pte);
            unsigned long vaddr = ((unsigned long)l2i << 21) | ((unsigned long)l3i << 12);
            int writable = (((pte >> 6) & 3) == 1);   /* AP=01：EL0 可写 */

            unsigned long child_flags;
            if (writable) {
                /* 父页降为只读 + COW；双方谁先写谁触发私有复制 */
                l3[l3i] = (pte & ~(3UL << 6)) | PTE_USER_RO | PTE_COW;
                child_flags = PTE_USER_RO | PTE_COW;
            } else {
                child_flags = pte & 0xFFFUL;           /* 保留原只读属性 */
                child_flags &= ~PTE_COW;
            }

            if (*ncopied >= 64) return -1;             /* 演示级上限 */
            get_page(paddr);                           /* 子进程新增一个映射者 */
            map_page(dst_pgdir, vaddr, paddr, child_flags);
            copied[*ncopied][0] = vaddr;
            copied[*ncopied][1] = paddr;
            (*ncopied)++;
        }
    }
    return 0;
}

int sys_fork(struct pt_regs *regs) {
    int id = -1;
    for (int i = 1; i < MAX_TASKS; i++) if (tasks[i].state == TASK_FREE) { id = i; break; }
    if (id < 0) return -1;
    unsigned long kstack = alloc_page();
    unsigned long fp = alloc_page();
    unsigned long *pgdir = create_user_pgdir();
    if (!kstack || !fp || !pgdir) {
        if (kstack) put_page(kstack);
        if (fp) put_page(fp);
        if (pgdir) free_user_pgdir(pgdir);
        return -1;
    }

    /* Phase 10：COW 共享父进程用户页（不复制内容） */
    unsigned long copied[64][2];
    int ncopied = 0;
    if (copy_user_pages(pgdir, copied, &ncopied) != 0) {
        /* 回滚：先 put 已 get 的共享页，再只释放子页表（避免二次 put） */
        for (int i = 0; i < ncopied; i++) put_page(copied[i][1]);
        free_user_pgdir_tables(pgdir);
        put_page(kstack);
        put_page(fp);
        return -1;
    }

    /* 父进程 PTE 已改成只读+COW：刷新 TLB，让后续写立即触发缺页 */
    __asm__ volatile("tlbi vmalle1; dsb sy; isb");
    kprintf("[cow] fork pid=%d: shared %d pages (eager fork would copy %d), free_pages=%d\n",
            current->tid, ncopied, ncopied, (int)mm_free_pages());

    /* 复制父进程 FP 现场到子进程的 FP 页 */
    if (current->fp_ctx)
        for (int i = 0; i < (int)(sizeof(struct fp_context) / 8); i++)
            ((volatile unsigned long *)fp)[i] = ((volatile unsigned long *)current->fp_ctx)[i];

    struct task_struct *t = &tasks[id];
    t->tid = next_tid++; t->parent_tid = current->tid;
    t->kstack = kstack; t->ustack = 0;  /* 栈页已在 pgdir 的 L3 中，free_user_pgdir 统一回收 */
    t->pg_dir = pgdir;
    t->brk_start = current->brk_start;  /* 子进程继承父进程的堆区间 */
    t->brk = current->brk;
    t->fp_ctx = fp;
    vfs_fd_fork(t->fd, current->fd);    /* 复制 fd 视图：共享 file 对象，引用计数 +1 */
    signal_task_fork(t, current);       /* 信号状态继承：pending/mask/handler 表 */
    /* demand paging 的记录/镜像随 fork 继承（指向同一常驻镜像，不复制字节） */
    t->pending_count = current->pending_count;
    for (int i = 0; i < current->pending_count; i++) t->pending_pages[i] = current->pending_pages[i];
    t->image = current->image;
    t->image_len = current->image_len;
    /* 复制 trapframe：regs 即当前陷入内核时保存的现场，作为父现场 */
    struct pt_regs *parent_regs = regs;
    struct pt_regs *child_regs = (struct pt_regs *)(kstack + 4096 - sizeof(struct pt_regs));
    for (int i = 0; i < (int)(sizeof(struct pt_regs) / 8); i++)
        ((volatile unsigned long *)child_regs)[i] = ((volatile unsigned long *)parent_regs)[i];
    child_regs->x[0] = 0;  /* 子进程 fork 返回 0 */
    t->cpu_context.sp = (unsigned long)child_regs;
    t->cpu_context.pc = (unsigned long)ret_from_fork;
    sched_enqueue(this_cpu_id(), t);
    return t->tid;
}

    /* 从用户空间拷贝一串 NUL 结尾字符串到内核缓冲（逐页校验，最多 max 字节含 NUL）。
      用于 execve 的 path/argv/envp 拷贝；坏指针返回 -EFAULT。 */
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

#define MAX_ARGV 16      /* 单个 execve 最多参数数 */
#define MAX_ARG_LEN 64   /* 单个参数字符串最长字节 */

static char kargv_buf[MAX_ARGV][MAX_ARG_LEN];  /* argv 字符串的内核缓冲 */
static const char *kargv[MAX_ARGV + 1];        /* 内核侧 argv 指针数组 */
static char kenvp_buf[MAX_ARGV][MAX_ARG_LEN];  /* envp 字符串的内核缓冲 */
static const char *kenvp[MAX_ARGV + 1];        /* 内核侧 envp 指针数组 */

    /* 逐项把用户空间 argv/envp 数组拷入内核缓冲。返回 -EFAULT 表示坏指针。
      argv=0/envp=0 视为空数组。 */
static int copy_argv_envp(const char **argv, const char **envp) {
    int argc = 0, envc = 0;
    if (argv) {
        for (int i = 0; i < MAX_ARGV; i++) {
            unsigned long p;
            if (copy_from_user(&p, (const void *)((unsigned long)argv + i * 8), 8) < 0)
                return -EFAULT;
            if (p == 0) break;               /* 数组结尾 NULL */
            if (strncpy_from_user(kargv_buf[i], (const char *)p, MAX_ARG_LEN) < 0)
                return -EFAULT;
            kargv[i] = kargv_buf[i];
            argc++;
        }
    }
    kargv[argc] = 0;
    if (envp) {
        for (int i = 0; i < MAX_ARGV; i++) {
            unsigned long p;
            if (copy_from_user(&p, (const void *)((unsigned long)envp + i * 8), 8) < 0)
                return -EFAULT;
            if (p == 0) break;
            if (strncpy_from_user(kenvp_buf[i], (const char *)p, MAX_ARG_LEN) < 0)
                return -EFAULT;
            kenvp[i] = kenvp_buf[i];
            envc++;
        }
    }
    kenvp[envc] = 0;
    return 0;
}

    /* sys_execve：以新镜像替换当前进程，并把 argv/envp 传进新程序的初始栈。
      path 目前是嵌入程序的名字（P8 接 VFS 前的占位来源）。
      Bug 修复：新镜像先在"全新页表"里备好（含新栈页），任何失败（-EFAULT/-ENOENT/
      -ENOMEM）都只销毁新页表，旧镜像原样保留；全部成功后才释放旧页表并切换 ttbr0。 */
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
    const unsigned char *newprog = 0;

    /* Phase 8：先按路径查 initramfs；没有归档/条目时回退到嵌入数组（引导兜底）。
       path 为空时沿用"默认程序"语义（find_prog(NULL) → hello）。 */
    const struct fs_entry *ent = initramfs_lookup(pathbuf[0] ? pathbuf : 0);
    if (ent) { newprog = ent->data; new_len = ent->len; }
    else     { newprog = find_prog(pathbuf[0] ? pathbuf : 0, &new_len); }
    if (!newprog) return -ENOENT;      /* 两条来源都没有：无此程序 */

    /* 2) 拷贝 argv/envp 进内核缓冲（坏指针 → -EFAULT，此刻尚未动旧镜像） */
    if (copy_argv_envp(argv, envp) < 0) return -EFAULT;

    /* 3) 在全新页表里准备新镜像与新栈：失败只释放 new_pgdir，旧现场不受影响 */
    unsigned long *new_pgdir = create_user_pgdir();
    if (!new_pgdir) return -ENOMEM;
    unsigned long new_ustack = alloc_page();
    if (!new_ustack) { free_user_pgdir(new_pgdir); return -ENOMEM; }
    map_page(new_pgdir, USER_STACK_BASE, new_ustack, PTE_USER_RW);

    /* Phase 10：demand paging 记录先放临时缓冲，全部成功后才写入 current。
       这样任何失败点（-ENOMEM 等）都不会破坏旧程序的 pending/image。 */
    struct pending_page *tmp = (struct pending_page *)kmalloc(
        sizeof(struct pending_page) * MAX_PENDING_PAGES);
    if (!tmp) { free_user_pgdir(new_pgdir); return -ENOMEM; }

    unsigned long entry = 0;
    int npend = 0;
    if (elf_load(new_pgdir, newprog, new_len, &entry, tmp, MAX_PENDING_PAGES, &npend) != 0 || !entry) {
        kfree(tmp);
        free_user_pgdir(new_pgdir);   /* 连带 put new_ustack */
        return -ENOMEM;
    }
    unsigned long sp = build_user_stack(new_pgdir, kargv, kenvp);
    if (!sp) { kfree(tmp); free_user_pgdir(new_pgdir); return -ENOMEM; }

    /* 4) 先切 TTBR0 到新页表（新页表同样共享内核高半映射），再释放旧页表。
       顺序很重要：若先 free 旧 L0，而 TTBR0 仍指向它，任何 TLB miss/中断
       都会 walk 到已释放页 → 内核 prefetch abort（本 phase 实踩）。 */
    unsigned long *old_pgdir = current->pg_dir;
    current->pg_dir = new_pgdir;
    __asm__ volatile("msr ttbr0_el1, %0; isb" :: "r"(new_pgdir));
    __asm__ volatile("tlbi vmalle1; dsb sy; isb");
    free_user_pgdir(old_pgdir);

    current->ustack = new_ustack;
    current->brk_start = USER_HEAP_BASE;  /* 新镜像从干净堆开始 */
    current->brk = USER_HEAP_BASE;
    signal_task_exec(current);            /* exec 后已捕获 handler 复位为默认 */

    /* 接管新镜像的 demand 记录（常驻镜像指针在 initramfs/嵌入数组，不复制字节） */
    current->pending_count = npend;
    for (int i = 0; i < npend; i++) current->pending_pages[i] = tmp[i];
    current->image = newprog;
    current->image_len = new_len;
    kfree(tmp);

    regs->pc = entry;
    regs->sp = sp;
    regs->pstate = 0;
    return 0;
}

    /* sys_wait：轮询等待任一子进程退出；status 经 copy_to_user 写回用户空间。
      有子进程但都未退出则让出 CPU（schedule）等它们；无子进程返回 -ECHILD。 */
int sys_wait(struct pt_regs *regs, int *status) {
    (void)regs;
    while (1) {
        int found = 0;
        struct task_struct *zt = 0;
        int ztid = 0, zcode = 0;

        unsigned long flags;
        spin_lock_irqsave(&sched_lock, flags);
        for (int i = 0; i < MAX_TASKS; i++) if (tasks[i].parent_tid == current->tid) {
            found = 1;
            if (tasks[i].state == TASK_ZOMBIE) {
                zt = &tasks[i]; ztid = tasks[i].tid; zcode = tasks[i].exit_code;
                break;
            }
        }
        spin_unlock_irqrestore(&sched_lock, flags);

        if (zt) {
            if (status && copy_to_user(status, &zcode, sizeof(int)) < 0) return -EFAULT;
            reap_task(zt);              /* 回收子进程资源（可能触发 mm/heap 锁） */
            return ztid;
        }
        if (!found) return -ECHILD;
        schedule();                     /* 有子进程但未退出，让出 CPU 等它 */
    }
}

int sys_exit(int code) {
    current->exit_code = code;
    thread_exit();
    return 0;   /* 不会返回 */
}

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

void schedule(void) {
    int cpu = this_cpu_id();
    if (cpu < 0 || cpu >= NCPU) cpu = 0;

    unsigned long flags;
    spin_lock_irqsave(&sched_lock, flags);

    struct task_struct *prev = percpu_current[cpu];
    /* 正在运行的真实任务重新入本核队列（idle 不入队） */
    if (prev && prev->state == TASK_RUNNING && !task_is_idle(prev))
        rq_push_locked(cpu, prev);

    struct task_struct *next = rq_pop_locked(cpu);
    if (!next) next = steal_locked(cpu);          /* 本核空 → 偷一个 */

    if (!next) {
        /* 没有可运行任务：若当前真实任务在跑，就继续跑；idle 则返回去 wfe */
        if (prev && !task_is_idle(prev) && prev->state == TASK_RUNNABLE)
            prev->state = TASK_RUNNING;
        spin_unlock_irqrestore(&sched_lock, flags);
        return;
    }
    if (next == prev) {
        next->state = TASK_RUNNING;
        spin_unlock_irqrestore(&sched_lock, flags);
        return;
    }

    next->state = TASK_RUNNING;
    percpu_current[cpu] = next;
    spin_unlock_irqrestore(&sched_lock, flags);

    /* 切换页表：用户任务用自己的 TTBR0；内核/idle 用内核页表 */
    if (next->pg_dir) {
        __asm__ volatile("msr ttbr0_el1, %0; isb" :: "r"(next->pg_dir));
        __asm__ volatile("tlbi vmalle1; dsb sy; isb");
    } else {
        __asm__ volatile("msr ttbr0_el1, %0; isb" :: "r"(kernel_pgdir));
        __asm__ volatile("tlbi vmalle1; dsb sy; isb");
    }
    cpu_switch_to(prev, next);   /* prev 一定非空（idle 也是合法 task_struct） */

    /* 运行在被调度者栈/页表上后，回收延迟队列 */
    reap_pending_zombies();
}
