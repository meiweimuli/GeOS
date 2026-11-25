#pragma once
#include "pt_regs.h"
#include "vfs.h"
#include "signal.h"
#include "mm.h"
#include "smp.h"
    /* proc.h — 进程控制块与调度（fork/execve/wait + 用户态地基 + fd 表 + 信号 + COW/demand） */

struct cpu_context {
    unsigned long x19, x20, x21, x22, x23, x24, x25, x26, x27, x28;
    unsigned long fp;
    unsigned long sp;
    unsigned long pc;
};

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
    struct file *fd[MAX_FD];         /* 0xa8 每进程 fd 表（0/1/2=console；fork 复制视图） */
    unsigned long pending;           /* 挂起信号位图（1<<signum） */
    unsigned long mask;              /* 屏蔽字位图：置位表示暂不递达 */
    unsigned long sig_skip;          /* fault 递达后需跳过故障指令的信号位图 */
    struct sigaction sigact[NSIG];   /* 每信号 handler + 用户 trampoline */
    /* Phase 10：demand paging 的待加载页记录（exec/首次创建时填写） */
    struct pending_page pending_pages[MAX_PENDING_PAGES];
    int pending_count;
    const unsigned char *image;      /* 当前程序镜像（initramfs/嵌入数组，常驻） */
    unsigned long image_len;
};
    /* 注意：fp_ctx 必须位于偏移 0xa0，sched.S 中 FP_CTX_OFF=160 与其一致，
       proc.c 里有编译期校验（offsetof）。改字段顺序需同步改 sched.S。 */

#define TASK_FREE 0
#define TASK_RUNNABLE 1
#define TASK_RUNNING 2
#define TASK_ZOMBIE 3
#define TASK_KILLED 4   /* 被杀但资源尚未回收（等 schedule 切走后由延迟队列回收） */
#define TASK_STOPPED 5  /* SIGSTOP 暂停；SIGCONT 置回 RUNNABLE */

void proc_init(void);
int thread_create(void (*fn)(void));
int thread_create_user(const unsigned char *prog, unsigned int prog_len,
                       const char **argv);
    /* 按路径从 initramfs 创建用户进程；找不到则回退到嵌入数组（引导兜底） */
int thread_create_user_path(const char *path, const char **argv);
int sys_fork(struct pt_regs *regs);
int sys_execve(struct pt_regs *regs, const char *path,
               const char **argv, const char **envp);
int sys_wait(struct pt_regs *regs, int *status);
int sys_exit(int code);
long sys_brk(unsigned long addr);
void schedule(void);
void thread_yield(void);
void thread_exit(void);

    /* 用户态同步 fault 的杀进程入口：打印现场 → 回收资源 → 调度走 */
void kill_current_process(struct pt_regs *regs, unsigned long ec, unsigned long far);

    /* 信号默认终止路径：打印 signal N 后复用 P6 的延迟回收/调度逻辑 */
void proc_terminate_with_signal(struct pt_regs *regs, int signum);

    /* 按 tid 查找存活任务（信号 kill 用） */
struct task_struct *proc_find(int tid);

    /* 共享回收辅助：释放 task 的 kstack/pg_dir/fp_ctx，槽位置为 FREE */
void reap_task(struct task_struct *t);

    /* Phase 11：每核 current（用 cpu 号索引；MPIDR.Aff0 为核号） */
extern struct task_struct *percpu_current[NCPU];
#define current (percpu_current[this_cpu_id()])

    /* 次核上线时初始化本核调度状态（smp.c 调用） */
void proc_cpu_online(int cpu);
    /* 把任务加入指定核就绪队列（跨核时发 SGI） */
void sched_enqueue(int cpu, struct task_struct *t);
    /* 返回本核 current（供 sched.S/ret_from_fork 使用） */
struct task_struct *smp_current(void);

void cpu_switch_to(struct task_struct *prev, struct task_struct *next);
void thread_start(void);
void ret_from_fork(void);

    /* 由 sched.S 调用：回收上一个退出线程的栈 */
void reap_zombie_stack(void);
