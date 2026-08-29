    /* proc.c — 进程管理（fork/exec/wait）极简版 */
#include "proc.h"
#include "mm.h"
#include "pt_regs.h"
#include "kprintf.h"
#include "elf.h"
#include "user_elf.h"
#include "irq.h"

#define MAX_TASKS 8
static struct task_struct tasks[MAX_TASKS];
struct task_struct *current = 0;
static int next_tid = 1;

extern void thread_start(void);
extern void ret_from_fork(void);
void thread_entry_wrapper(void (*fn)(void));
extern unsigned long *create_user_pgdir(void);
extern void map_page(unsigned long *pg_dir, unsigned long vaddr, unsigned long paddr, unsigned long flags);

    /* 待回收的退出栈页链表：thread_exit 切走前记录，由下一位获得 CPU 者在切换完成后回收 */
static unsigned long zombie_stacks = 0;

static void zombie_push(unsigned long p) {
    *(unsigned long *)p = zombie_stacks;
    zombie_stacks = p;
}

void reap_zombie_stack(void) {
    while (zombie_stacks) {
        unsigned long s = zombie_stacks;
        zombie_stacks = *(unsigned long *)s;
        free_page(s);
    }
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
    current = &tasks[0];
    __asm__ volatile("mov %0, sp" : "=r"(tasks[0].cpu_context.sp));
    kernel_pgdir = pg_l0;
}

    /* 内核线程（EL1） */
int thread_create(void (*fn)(void)) {
    int id = -1;
    for (int i = 1; i < MAX_TASKS; i++) if (tasks[i].state == TASK_FREE) { id = i; break; }
    if (id < 0) return -1;
    unsigned long kstack = alloc_page();
    if (!kstack) return -1;
    struct task_struct *t = &tasks[id];
    t->tid = next_tid++; t->parent_tid = current->tid;
    t->kstack = kstack; t->ustack = 0; t->pg_dir = 0;
    t->state = TASK_RUNNABLE;
    unsigned long sp_top = kstack + 4096; sp_top &= ~15UL;
    t->cpu_context.sp = sp_top;
    t->cpu_context.pc = (unsigned long)thread_start;
    t->cpu_context.x19 = (unsigned long)fn;
    return t->tid;
}

    /* 用户线程（EL0，带独立页表） */
int thread_create_user(void (*fn)(void)) {
    int id = -1;
    for (int i = 1; i < MAX_TASKS; i++) if (tasks[i].state == TASK_FREE) { id = i; break; }
    if (id < 0) return -1;
    unsigned long kstack = alloc_page();
    unsigned long ustack = alloc_page();
    unsigned long *pgdir = create_user_pgdir();
    if (!kstack || !ustack || !pgdir) {
        if (kstack) free_page(kstack);
        if (ustack) free_page(ustack);
        if (pgdir) free_user_pgdir(pgdir);
        return -1;
    }
    /* 映射用户代码与栈到 0x400000 / 0x410000 */
    unsigned long code = alloc_page();
    if (!code) {
        free_page(kstack);
        free_page(ustack);
        free_user_pgdir(pgdir);
        return -1;
    }
    unsigned long stack = ustack;  /* 复用 ustack 页作为用户栈物理页 */
    /* 把 fn 的代码简单复制到 code 页（教学简化） */
    for (int i = 0; i < 4096; i++) ((volatile char*)code)[i] = ((volatile char*)fn)[i];
    map_page(pgdir, 0x400000, code, (1UL<<6));
    map_page(pgdir, 0x410000, stack, (1UL<<6));

    struct task_struct *t = &tasks[id];
    t->tid = next_tid++; t->parent_tid = current->tid;
    t->kstack = kstack; t->ustack = ustack; t->pg_dir = pgdir;
    t->state = TASK_RUNNABLE;
    struct pt_regs *regs = (struct pt_regs *)(kstack + 4096 - sizeof(struct pt_regs));
    for (int i = 0; i < 31; i++) regs->x[i] = 0;
    regs->sp = 0x410000 + 4096;
    regs->pc = 0x400000;
    regs->pstate = 0;
    t->cpu_context.sp = (unsigned long)regs;
    t->cpu_context.pc = (unsigned long)ret_from_fork;
    return t->tid;
}

void thread_entry_wrapper(void (*fn)(void)) { fn(); thread_exit(); }

void thread_exit(void) {
    current->state = TASK_ZOMBIE;
    /* 孤儿收养 */
    for (int i = 0; i < MAX_TASKS; i++) if (tasks[i].parent_tid == current->tid) tasks[i].parent_tid = 1;
    /* kstack/页表由 sys_wait 收割，此处仅切走（不会 free 正在运行的栈） */
    irq_disable();
    schedule();
    while (1) {}
}

int sys_fork(struct pt_regs *regs) {
    int id = -1;
    for (int i = 1; i < MAX_TASKS; i++) if (tasks[i].state == TASK_FREE) { id = i; break; }
    if (id < 0) return -1;
    unsigned long kstack = alloc_page();
    unsigned long *pgdir = create_user_pgdir();
    if (!kstack || !pgdir) {
        if (kstack) free_page(kstack);
        if (pgdir) free_user_pgdir(pgdir);
        return -1;
    }

    /* 复制用户页（教学简化：仅两页 0x400000 代码与 0x410000 栈） */
    unsigned long copied[2] = {0, 0};   /* 记录已复制到子进程的物理页，供失败回滚 */
    for (int idx = 0; idx < 2; idx++) {
        unsigned long vaddr = (idx==0)?0x400000:0x410000;
        /* 沿父进程页表逐级下钻取物理页：
           先 L0[0]→L1（低 1G 内 l0i 恒 0），再 L1[0]→L2，再 L2[2MB 索引]→L3 */
        unsigned long *l1 = (unsigned long*)(current->pg_dir[0] & ~0xFFFUL);
        unsigned long *l2 = (unsigned long*)(l1[0] & ~0xFFFUL);
        unsigned long *l3 = (unsigned long*)(l2[(vaddr>>21)&0x1FF] & ~0xFFFUL);
        if (!l3) continue;                  /* 该 2MB 区未建 L3 表 */
        unsigned long pte = l3[(vaddr>>12)&0x1FF];
        if (!(pte & 1)) continue;           /* 该 4KB 页未映射 */
        unsigned long src_pa = pte & ~0xFFFUL;  /* 取父进程物理页（去掉属性位） */
        unsigned long dst_pa = alloc_page();    /* 为子进程分配新页 */
        if (!dst_pa) {
            /* 回滚：释放子进程已复制的页（copied 记录），再释放 kstack/pgdir，避免泄漏 */
            for (int j = 0; j < idx; j++) if (copied[j]) free_page(copied[j]);
            free_page(kstack);
            free_user_pgdir(pgdir);
            return -1;
        }
        for (int i = 0; i < 4096; i++) ((volatile char*)dst_pa)[i] = ((volatile char*)src_pa)[i];  /* 内容复制 */
        map_page(pgdir, vaddr, dst_pa, (1UL<<6));   /* 映射到子进程页表（EL0 RW） */
        copied[idx] = dst_pa;
    }

    struct task_struct *t = &tasks[id];
    t->tid = next_tid++; t->parent_tid = current->tid;
    t->kstack = kstack; t->ustack = 0;  /* 栈页已在 pgdir 的 L3 中，free_user_pgdir 统一回收 */
    t->pg_dir = pgdir;
    t->state = TASK_RUNNABLE;
    /* 复制 trapframe：regs 即当前陷入内核时保存的现场（EL0/EL1 通用），作为父现场 */
    struct pt_regs *parent_regs = regs;
    struct pt_regs *child_regs = (struct pt_regs *)(kstack + 4096 - sizeof(struct pt_regs));  /* 子内核栈顶预留 pt_regs */
    for (int i = 0; i < (int)(sizeof(struct pt_regs)/8); i++) ((volatile unsigned long*)child_regs)[i] = ((volatile unsigned long*)parent_regs)[i];  /* 逐字复制现场 */
    child_regs->x[0] = 0;  /* 子进程返回 0 */
    t->cpu_context.sp = (unsigned long)child_regs;   /* 首次切入时 sp 指向子 trapframe */
    t->cpu_context.pc = (unsigned long)ret_from_fork; /* 切入后走 ret_from_fork 恢复并 eret */
    return t->tid;
}

int sys_exec(const char *name) {
    (void)name;
    extern unsigned char user2_elf[];
    extern unsigned int user2_elf_len;
    /* 沿当前进程页表定位旧代码页所在 L3 表 */
    unsigned long *l1 = (unsigned long*)(current->pg_dir[0] & ~0xFFFUL);
    unsigned long *l2 = (unsigned long*)(l1[0] & ~0xFFFUL);
    unsigned long *l3 = (unsigned long*)(l2[(0x400000>>21)&0x1FF] & ~0xFFFUL);
    if (l3) {
        /* 释放旧代码页（0x400000），保留 0x410000 用户栈页映射 */
        unsigned long pte = l3[(0x400000>>12)&0x1FF];
        if (pte & 1) { free_page(pte & ~0xFFFUL); l3[(0x400000>>12)&0x1FF] = 0; }
        /* 若栈页也被清了（如首次加载），用 current->ustack 重映射到 0x410000 */
        if (!(l3[(0x410000>>12)&0x1FF] & 1) && current->ustack) {
            map_page(current->pg_dir, 0x410000, current->ustack, (1UL<<6));
        }
    }
    /* 若是 ELF 则用加载器，否则按扁平二进制直接映射到 0x400000 */
    if (user2_elf_len && user2_elf[0] == 0x7f) {
        unsigned long entry = 0;
        if (elf_load(current->pg_dir, user2_elf, &entry) != 0) return -1;  /* 加载失败不改变现场 */
        struct pt_regs *regs = (struct pt_regs *)(current->kstack + 4096 - sizeof(struct pt_regs));
        regs->pc = entry;               /* 新程序入口 */
        regs->sp = 0x410000 + 4096;     /* 用户栈顶 */
    } else {
        unsigned long paddr = alloc_page();
        if (!paddr) return -1;
        for (unsigned int i = 0; i < user2_elf_len && i < 4096; i++) ((volatile unsigned char *)paddr)[i] = user2_elf[i];  /* 拷入程序字节 */
        map_page(current->pg_dir, 0x400000, paddr, (1UL<<6));
        struct pt_regs *regs = (struct pt_regs *)(current->kstack + 4096 - sizeof(struct pt_regs));
        regs->pc = 0x400000;
        regs->sp = 0x410000 + 4096;
    }
    __asm__ volatile("tlbi vmalle1; dsb sy; isb");  /* 刷新 TLB，让新页表生效 */
    return 0;
}

int sys_wait(int *status) {
    while (1) {
        int found = 0;
        for (int i = 0; i < MAX_TASKS; i++) if (tasks[i].parent_tid == current->tid) {
            found = 1;                       /* 存在子进程 */
            if (tasks[i].state == TASK_ZOMBIE) {   /* 子进程已退出，可收割 */
                if (status) *status = tasks[i].exit_code;  /* 取退出码 */
                int tid = tasks[i].tid;
                if (tasks[i].kstack) free_page(tasks[i].kstack);   /* 回收子内核栈 */
                if (tasks[i].pg_dir) free_user_pgdir(tasks[i].pg_dir); /* 回收子页表+数据页 */
                tasks[i].state = TASK_FREE;  /* 槽位释放 */
                return tid;
            }
        }
        if (!found) return -1;   /* 无子进程 */
        schedule();              /* 有子进程但未退出，让出 CPU 等它 */
    }
}

int sys_exit(int code) {
    current->exit_code = code;
    thread_exit();
    return 0;
}

void schedule(void) {
    int cur = current - tasks;
    int nxt = -1;
    for (int i = 1; i < MAX_TASKS; i++) {
        int idx = (cur + i) % MAX_TASKS;
        if (tasks[idx].state == TASK_RUNNABLE) { nxt = idx; break; }
    }
    if (nxt < 0) return;
    struct task_struct *prev = current;
    struct task_struct *next = &tasks[nxt];
    next->state = TASK_RUNNING;
    if (prev->state == TASK_RUNNING) prev->state = TASK_RUNNABLE;
    current = next;
    /* 切换页表 */
    if (next->pg_dir) {
        __asm__ volatile("msr ttbr0_el1, %0; isb" :: "r"(next->pg_dir));
        __asm__ volatile("tlbi vmalle1; dsb sy; isb");
    } else {
        __asm__ volatile("msr ttbr0_el1, %0; isb" :: "r"(kernel_pgdir));
        __asm__ volatile("tlbi vmalle1; dsb sy; isb");
    }
    cpu_switch_to(prev, next);
}