# GeOS Phase 8 详解：VFS 与 initramfs

> Phase 7 让用户程序用自写 libmini 编译，但程序仍以 `user_elf.c` 字节数组写死在内核里，
> 内核没有"文件"概念，`execve` 的 path 只是占位。
> Phase 8 交付内核第一个文件子系统：**每进程 fd 表 + file_ops 抽象的极简 VFS**、
> **cpio newc initramfs 解析**、以及 **exec-from-path**。
>
> 对应《操作系统》里：文件描述符与打开文件表、VFS 接口抽象、设备文件、
> 归档文件系统、路径解析、`fstat/isatty` 语义、系统调用面扩展。

---

## 0. 与 phase7 的差异

| 维度 | phase7 | phase8（本阶段） | 原因 |
|------|--------|-------------------|------|
| 程序来源 | `user_elf.c` 单一嵌入数组 | cpio newc initramfs 按路径查找；嵌入数组保留作回退 | 程序/数据成为"文件" |
| 内核文件概念 | 无 | `struct file` + `file_ops` + 每进程 `fd[MAX_FD]` | VFS 基础 |
| 文件系统调用 | 无（只有 write fd1/2） | `open/read/write/close/lseek/fstat` | 真正的文件 I/O |
| fd0/1/2 | write 只接受 1/2 | 0/1/2 = console 字符设备（可读可写可 fstat） | 统一设备语义 |
| exec | 按名字查嵌入数组 | 按路径查 initramfs；失败回退嵌入数组 | exec-from-path |
| fstat/isatty | 无 | console 返回字符设备 mode；文件返回 size | stdio/演示需要 |
| 构建 | 逐程序 `regen-user` | 用户程序+数据 → 真实 `cpio` 归档 → `initramfs_data.c/h` | 改文件即换程序 |
| 演示 | hello/args/malloc-test/crash/float | hello/args/cat/ls/exec/crash/float×2 | cat/ls/exec 展示文件系统 |
| 内核栈 | `.bss` 后直接预留 | 栈底 `ALIGN(16)` | SP 必须 16B 对齐，否则对齐异常 |
| MAX_TASKS | 8 | 12 | 8 个演示进程 + idle |

> **本 phase 暴露并修复的 bug**：新增 `fd[16]` 等字段后 `.bss` 变大，`stack_bottom`
> 恰好不再 16 字节对齐；`SP` 未对齐时一次 `stp` 就触发 EL1 Alignment Fault
> （ESR 0x96000061），内核连第一行 `Hello` 都打不出来。修复：链接脚本在
> `stack_bottom` 前 `ALIGN(16)`（见 §7）。

---

## 1. 文件清单（`diff -rq phase7/ phase8/`，排除构建产物）

新增：
```
vfs.h
vfs.c
initramfs.h
initramfs.c
tools/mkinitramfs.py
user/cat.c
user/ls.c
user/exec.c
user/motd.txt
```

修改：
```
Makefile
linker.ld
kernel.c
proc.h
proc.c
syscall.h
syscall.c
uart.h
uart.c
tools/regen_user.py
user/Makefile
user/args.c
user/mini.h
user/mini_syscall.c
```

生成（脚本见 §9）：
```
initramfs_data.c / initramfs_data.h
user_elf.c / user_elf.h
```

下面每个新增/修改的源文件都有对应讲解代码块。

---

## 2. VFS：file 对象与 ops 抽象

### 2.1 `vfs.h`：接口与结构体

```c
#define MAX_FD 16               /* 每进程 fd 表长度（fd0..fd15） */
#define VFS_O_RDONLY 0
#define VFS_O_WRONLY 1

    /* fstat 返回给用户的最小元数据（两字段，与用户侧 struct stat 布局一致） */
struct kstat {
    unsigned long st_mode;      /* 文件类型 + 权限 */
    unsigned long st_size;      /* 常规文件字节数；字符设备为 0 */
};

    /* 后端操作表：VFS 层只认这张表，不关心背后是设备还是归档文件 */
struct file_ops {
    int  (*read)(struct file *f, void *buf, int len);
    int  (*write)(struct file *f, const void *buf, int len);
    long (*lseek)(struct file *f, long off, int whence);
    int  (*fstat)(struct file *f, struct kstat *st);
};

struct file {
    int                 type;   /* FILE_CONSOLE / FILE_REG */
    int                 refs;   /* 引用计数（fork 共享 file 对象时） */
    unsigned int        size;   /* 常规文件长度 */
    long                pos;    /* 当前读写偏移（每个打开实例独立） */
    const unsigned char *data;  /* initramfs 内的只读字节 */
    const struct file_ops *ops; /* 后端操作表 */
};
```

- **为什么用 ops 表**：`read/write/lseek/fstat` 的调用方不关心对象是 UART 还是归档文件；
  新增设备只需提供一套函数指针（P12 设备模型的雏形）。
- `pos` 放在 `file` 而不是 fd 表：`open` 产生新的打开实例，各自游标独立；
  `fork` 后父子共享同一个 `file`，游标也共享（这是 Unix 语义）。
- `refs` 解决"父子都关同一个 file"：引用计数归零才 `kfree`。

### 2.2 `vfs.c`：两种后端实现

```c
    /* console（fd0/1/2）：读 = 阻塞取一字符；写 = 逐字节 UART */
static int console_read(struct file *f, void *buf, int len) {
    (void)f;
    if (len <= 0) return 0;
    ((char *)buf)[0] = uart_getchar();
    return 1;
}
static int console_write(struct file *f, const void *buf, int len) {
    (void)f;
    const char *p = (const char *)buf;
    for (int i = 0; i < len; i++) uart_putchar(p[i]);
    return len;
}
static long console_lseek(struct file *f, long off, int whence) {
    (void)f; (void)off; (void)whence;
    return -ESPIPE;              /* 字符设备不可寻址 */
}
static int console_fstat(struct file *f, struct kstat *st) {
    (void)f;
    st->st_mode = VFS_S_IFCHR | 0666;
    st->st_size = 0;
    return 0;
}

    /* 常规文件：从 data+pos 拷贝；到 EOF 返回 0；写统一 -EROFS */
static int reg_read(struct file *f, void *buf, int len) {
    if (len <= 0) return 0;
    if (f->pos < 0 || (unsigned long)f->pos >= f->size) return 0;
    unsigned long avail = f->size - (unsigned long)f->pos;
    if ((unsigned long)len > avail) len = (int)avail;
    for (int i = 0; i < len; i++) ((char *)buf)[i] = (char)f->data[f->pos + i];
    f->pos += len;
    return len;
}
static long reg_lseek(struct file *f, long off, int whence) {
    long base;
    if (whence == VFS_SEEK_SET)      base = 0;
    else if (whence == VFS_SEEK_CUR) base = f->pos;
    else if (whence == VFS_SEEK_END) base = (long)f->size;
    else return -EINVAL;
    long np = base + off;
    if (np < 0) return -EINVAL;
    f->pos = np;
    return np;
}
```

- `reg_read` 的 `len` 截断是 POSIX 语义：读到文件尾时返回实际字节数，
  下一次 read 才返回 0（EOF）。
- `lseek` 允许越过文件尾（之后 read 立即 0），但拒绝负偏移；`console` 返回 `-ESPIPE`。
- mode 编码直接采用 POSIX：`S_IFCHR|0666` = 0x21B6，`S_IFREG|0444` = 0x8124。

### 2.3 fd 表：每进程一份，fork 共享 file 对象

```c
void vfs_fd_init(struct file **fds) {
    for (int i = 0; i < MAX_FD; i++) fds[i] = 0;
    fds[0] = &console_file;   /* 标准输入 */
    fds[1] = &console_file;   /* 标准输出 */
    fds[2] = &console_file;   /* 标准错误 */
}

void vfs_fd_fork(struct file **dst, struct file **src) {
    for (int i = 0; i < MAX_FD; i++) {
        dst[i] = src[i];
        if (dst[i]) vfs_file_get(dst[i]);   /* 引用计数 +1 */
    }
}

int vfs_fd_install(struct file **fds, struct file *f) {
    for (int i = 0; i < MAX_FD; i++) {
        if (!fds[i]) { fds[i] = f; return i; }
    }
    return -EMFILE;   /* fd 表满 */
}

int vfs_fd_close(struct file **fds, int fd) {
    if (fd < 0 || fd >= MAX_FD || !fds[fd]) return -EBADF;
    vfs_file_put(fds[fd]);
    fds[fd] = 0;
    return 0;
}
```

- fd0/1/2 共享同一个**静态** console 对象：它无状态，close 时不能 `kfree`；
  `vfs_file_put` 对 `FILE_CONSOLE` 直接返回。
- `fork` 后 fd 表是两份（各自可 close/重定向），但指向同一 `file` 对象
  （偏移与引用计数共享）——区别于 Linux 的 `CLONE_FILES`（连表都共享）。
- `vfs_fd_close_all` 在 `reap_task`/被杀进程路径调用，避免 fd 对象泄漏。

---

## 3. initramfs：解析 cpio newc

### 3.1 `initramfs.h`：扁平条目表

```c
#define FS_MAX_ENTRIES 32   /* 演示级上限 */

struct fs_entry {
    const char          *name;   /* 指向 cpio 内 NUL 结尾字符串（不复制） */
    const unsigned char *data;   /* 指向 cpio 内文件字节 */
    unsigned int         len;    /* 文件大小 */
    unsigned int         mode;   /* cpio 的权限/类型位 */
};

int initramfs_init(const unsigned char *cpio, unsigned int size);
int initramfs_init_embedded(void);
const struct fs_entry *initramfs_lookup(const char *path);
```

- 之所以"展开成扁平数组"而不是保留 cpio 原区按需扫描：文件数量小，
  一次解析后查找就是线性扫描，教学上最直观。
- `name/data` 都指向嵌入的 cpio 字节数组（只读），不额外分配内存。

### 3.2 `initramfs.c`：110 字节头部与 4 字节对齐

```c
#define NEWC_MAGIC "070701"
#define NEWC_HDR   110                     /* 6 + 13*8 */

static unsigned int hex8(const char *p) {  /* ASCII 十六进制字段 → 数值 */
    unsigned int v = 0;
    for (int i = 0; i < 8; i++) {
        char c = p[i];
        unsigned int d;
        if (c >= '0' && c <= '9') d = (unsigned int)(c - '0');
        else if (c >= 'a' && c <= 'f') d = (unsigned int)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') d = (unsigned int)(c - 'A' + 10);
        else return 0;
        v = (v << 4) | d;
    }
    return v;
}
static unsigned int align4(unsigned int v) { return (v + 3u) & ~3u; }

int initramfs_init(const unsigned char *cpio, unsigned int size) {
    entry_count = 0;
    if (!cpio || size < NEWC_HDR) return -22;
    unsigned int off = 0;
    while (off + NEWC_HDR <= size) {
        const char *h = (const char *)(cpio + off);
        if (/* magic != "070701" */) return -22;

        unsigned int mode     = hex8(h + 14);
        unsigned int filesize = hex8(h + 54);
        unsigned int namesize = hex8(h + 94);

        unsigned int name_off = off + NEWC_HDR;
        if (namesize == 0 || name_off + namesize > size) return -22;
        const char *name = (const char *)(cpio + name_off);
        if (name[namesize - 1] != '\0') return -22;
        if (name_eq(name, "TRAILER!!!")) break;

        unsigned int data_off = align4(name_off + namesize);
        if (data_off > size || filesize > size - data_off) return -22;
        if ((mode & 0170000u) == 0100000u && entry_count < FS_MAX_ENTRIES) {
            entries[entry_count].name = name;
            entries[entry_count].data = cpio + data_off;
            entries[entry_count].len  = filesize;
            entries[entry_count].mode = mode;
            entry_count++;
        }
        off = align4(data_off + filesize);
    }
    return entry_count;
}
```

- newc 头部字段全是 **8 字符 ASCII 十六进制**，不是二进制整数——必须自己 `hex8`。
- 偏移：`mode` 在 14、`filesize` 在 54、`namesize` 在 94（6 字节 magic + 前序字段）。
- 名字区与数据区都要按 4 字节对齐；忘记对齐会让后续头部错位（"下一个头部"全乱）。
- 只收常规文件（`mode & 0170000 == 0100000`），忽略目录项；`TRAILER!!!` 结束。
- 所有长度都做上界检查，避免恶意/损坏归档越界读内核内存。

### 3.3 路径查询：容忍前导 `/`

```c
const struct fs_entry *initramfs_lookup(const char *path) {
    if (!path) return 0;
    const char *p = path;
    while (*p == '/') p++;                 /* 跳过任意前导 '/' */
    for (int i = 0; i < entry_count; i++) {
        const char *n = entries[i].name;
        while (*n == '/') n++;
        if (name_eq(p, n)) return &entries[i];
    }
    return 0;
}
```

- 构建时 `cpio` 收到的是相对路径（`bin/hello`），所以归档名没有前导 `/`；
  用户/内核却希望写 `/bin/hello`。查找时把两边的前导 `/` 都剥掉即可。

---

## 4. 系统调用：文件 I/O 与 exec

### 4.1 `syscall.h`：编号与 errno

```c
    /* Phase 8：文件 I/O（沿用 Linux AArch64 编号；arm64 无 open，取 openat 的号 56） */
#define SYS_OPEN    56
#define SYS_CLOSE   57
#define SYS_LSEEK   62
#define SYS_READ    63
#define SYS_FSTAT   80

#define EMFILE  24  /* 打开的文件过多（fd 表满） */
#define ESPIPE  29  /* 不可寻址（字符设备 lseek） */
#define EROFS   30  /* 只读文件系统 */
```

- 编号与 Linux AArch64 一致：`openat=56, close=57, lseek=62, read=63, fstat=80`。
  arm64 没有 `open`，所以本项目的 `open` 借用 `openat` 的号（少一个 dirfd 参数）。
- 错误码继续沿用 P6 的负 errno 约定：内核返回负值，libmini wrapper 翻译成 `-1/errno`。

### 4.2 路径拷贝与 open

```c
static int copy_user_path(char *dst, const char *usr, int max) {
    if (!usr) return -EFAULT;
    for (int i = 0; i < max; i++) {
        if (copy_from_user(&dst[i], usr + i, 1) < 0) return -EFAULT;
        if (dst[i] == '\0') return 0;
    }
    dst[max - 1] = '\0';
    return -EINVAL;   /* 超长路径 */
}

static long sys_open_fn(struct pt_regs *regs, long path, long flags, long a2) {
    (void)regs; (void)a2;
    char pbuf[128];
    int r = copy_user_path(pbuf, (const char *)path, sizeof(pbuf));
    if (r < 0) return r;

    int err = 0;
    struct file *f = vfs_open_file(pbuf, (int)flags, &err);
    if (!f) return err;                          /* -ENOENT / -EROFS / -ENOMEM */
    int fd = vfs_fd_install(current->fd, f);
    if (fd < 0) { vfs_file_put(f); return fd; }  /* 表满 -EMFILE：回滚 */
    return fd;
}
```

- 逐字节 `copy_from_user` 让路径跨页也安全；不裸解引用用户指针。
- `vfs_open_file` 里 `flags & VFS_O_WRONLY` 直接 `-EROFS`：initramfs 只读。
- 失败路径必须 `vfs_file_put` 回滚，否则 kmalloc 的 file 对象泄漏。

### 4.3 read/write：统一走 ops

```c
static long sys_read_fn(struct pt_regs *regs, long fd, long buf, long len) {
    (void)regs;
    struct file *f = vfs_fd_get(current->fd, (int)fd);
    if (!f) return -EBADF;
    if (len < 0) return -EINVAL;

    char kbuf[256];
    long total = 0;
    while (total < len) {
        unsigned long n = (unsigned long)(len - total);
        if (n > sizeof(kbuf)) n = sizeof(kbuf);
        int r = f->ops->read(f, kbuf, (int)n);
        if (r < 0) return r;
        if (r == 0) break;                       /* 文件尾 */
        if (copy_to_user((void *)(buf + total), kbuf, (unsigned long)r) < 0)
            return -EFAULT;
        total += r;
    }
    return total;
}
```

- 先读进内核缓冲再 `copy_to_user`：既保证坏指针返回 `-EFAULT`，也让
  console/文件两种后端共用同一循环。
- 一次最多 256 字节，避免在仅 4KB 的内核栈上放超大缓冲。
- `close/lseek/fstat` 分别委托 `vfs_fd_close` / `ops->lseek` / `ops->fstat`。

### 4.4 系统调用表

```c
static const syscall_fn sys_call_table[SYS_CALL_TABLE_SIZE] = {
    [SYS_WRITE]   = sys_write_fn,
    [SYS_EXIT]    = sys_exit_fn,
    [SYS_GETPID]  = sys_getpid_fn,
    [SYS_FORK]    = sys_fork_fn,
    [SYS_EXECVE]  = sys_execve_fn,
    [SYS_WAIT]    = sys_wait_fn,
    [SYS_BRK]     = sys_brk_fn,
    /* Phase 8：文件 I/O */
    [SYS_OPEN]    = sys_open_fn,
    [SYS_READ]    = sys_read_fn,
    [SYS_CLOSE]   = sys_close_fn,
    [SYS_LSEEK]   = sys_lseek_fn,
    [SYS_FSTAT]   = sys_fstat_fn,
};
```

- 指定初始化器让"编号 → 函数"一目了然，未实现项保持 NULL → `-ENOSYS`。
- 越界 fd 不会进函数：`vfs_fd_get` 先做范围检查并返回 0 → `-EBADF`。

---

## 5. 进程侧：fd 表生命周期与 exec-from-path

### 5.1 `proc.h`：task_struct 增加 fd 表

```c
struct task_struct {
    /* ... cpu_context / state / tid / kstack / pg_dir / brk / fp_ctx ... */
    unsigned long fp_ctx;            /* 0xa0 浮点上下文页（物理地址，0=无） */
    struct file *fd[MAX_FD];         /* 0xa8 每进程 fd 表（0/1/2=console；fork 复制视图） */
};
```

- 新字段必须放在 `fp_ctx` **之后**：`sched.S` 里写死 `FP_CTX_OFF=160`，
  proc.c 的编译期 `offsetof` 校验会守住这个布局。

### 5.2 `proc.c`：初始化 / fork / 回收

```c
    t->brk_start = USER_HEAP_BASE; t->brk = USER_HEAP_BASE;
    t->fp_ctx = fp;
    vfs_fd_init(t->fd);                /* fd0/1/2 指向 console，其余为空 */

    /* fork：复制 fd 表（各自视图），共享 file 对象（引用计数 +1） */
    vfs_fd_fork(t->fd, current->fd);

void reap_task(struct task_struct *t) {
    vfs_fd_close_all(t->fd);           /* 先关 fd，再释放栈/页表 */
    if (t->kstack) free_page(t->kstack);
    /* ... */
}
```

- 被用户 fault 杀掉的进程走 `zombie_q` 延迟队列；`kill_current_process` 里也会
  `vfs_fd_close_all(current->fd)`，否则 fd 对象永久泄漏。
- `reap_task` 可能被重复调用（wai 收割后），`vfs_fd_close_all` 对 NULL 槽是幂等的。

### 5.3 `proc.c`：exec 先查 VFS，再回退嵌入数组

```c
static const unsigned char *find_prog(const char *name, unsigned int *len_out) {
    if (!name) { *len_out = prog_hello_len; return prog_hello; }
    const char *base = name;
    for (const char *p = name; *p; p++) if (*p == '/') base = p + 1;  /* /bin/x → x */
    if (str_eq(base, "hello")) { *len_out = prog_hello_len; return prog_hello; }
    /* ... args/cat/ls/exec/malloc-test/crash/float ... */
}

    /* sys_execve 内： */
    const struct fs_entry *ent = initramfs_lookup(pathbuf[0] ? pathbuf : 0);
    if (ent) { newprog = ent->data; new_len = ent->len; }
    else     { newprog = find_prog(pathbuf[0] ? pathbuf : 0, &new_len); }
    if (!newprog) return -ENOENT;
```

- 主路径是 VFS：`execve("/bin/hello")` → `initramfs_lookup` → ELF 字节。
- 回退路径保留 P7 的嵌入数组：当 initramfs 缺失/损坏时，仍能按 basename 启动，
  方便引导调试（也满足"无 initramfs 也能跑"的验收）。
- `elf_load` 本来就接受 `(data,len)` 字节源，因此本 phase 无需改加载器签名。

---

## 6. `kernel.c`：启动时解析归档并打印条目

```c
    int nfiles = initramfs_init_embedded();
    if (nfiles < 0) {
        kprintf("initramfs: none (fallback to embedded programs)\n");
    } else {
        kprintf("initramfs: %d files\n", nfiles);
        for (int i = 0; i < initramfs_count(); i++) {
            const struct fs_entry *e = initramfs_get(i);
            kprintf("  [initramfs] /%s (%d bytes)\n", e->name, (int)e->len);
        }
    }

    thread_create_user_path("/bin/hello", hello_argv);
    thread_create_user_path("/bin/args",  args_argv);
    thread_create_user_path("/bin/cat",   cat_argv);
    thread_create_user_path("/bin/ls",    ls_argv);
    thread_create_user_path("/bin/exec",  exec_argv);
    thread_create_user_path("/bin/crash", crash_argv);
    thread_create_user_path("/bin/float", float1_argv);
    thread_create_user_path("/bin/float", float2_argv);
```

- 启动打印全部条目，直接与 `cpio -t` 的输出对照（任务 3.2 验证）。
- 八个演示进程覆盖：printf/argv、字符串、cat、ls、exec、fault、浮点×2。
- `MAX_TASKS` 从 8 提升到 12（8 用户进程 + idle）。

---

## 7. `linker.ld`：内核栈 16 字节对齐（本 phase 的 bug 修复）

```ld
    .bss : {
        . = ALIGN(16);
        __bss_start = .;
        *(COMMON)
        *(.bss)
        . = ALIGN(16);          /* 栈底按 16 字节对齐：SP 必须 16B 对齐 */
        stack_bottom = .;
        . = . + 0x10000;        /* 64KB 内核栈 */
        stack_top = .;
        __bss_end = .;
    }
```

- AArch64 要求任何使用 `SP` 的内存访问（`stp/ldp` 等）满足 16 字节对齐；
  否则触发 **Alignment Fault**（ESR.DFSC=0b100001）。
- 新增 `fd[16]` 等 BSS 后 `stack_bottom` 变成 `...ba4`，`SP` 一压栈就异常，
  表现是"内核连第一行输出都没有"——本 phase 调试时真实踩到。
- 修复只加一个 `ALIGN(16)`：`stack_bottom` 对齐后，`+0x10000` 仍对齐，
  `stack_top` 自然对齐。

---

## 8. `uart.h/c`：console 输入

```c
char uart_getchar(void) {
    while (UART0_FR & (1u << 4)) { /* 轮询等待输入：FR bit4=RXFE(1=空) */ }
    return (char)(UART0_DR & 0xFF);   /* 低 8 位即字符 */
}
```

- 之前只有输出；`console_read` 需要输入，故补一个阻塞读。
- RXFE（Receive FIFO Empty）在 FR 的 bit4，1 表示 FIFO 空、需要继续等；
  读出 DR 即清除中断/取走字符。QEMU 的 `-nographic` 会把终端输入接到串口。

---

## 9. 构建：真实 cpio 归档 → C 数组

### 9.1 顶层 `Makefile`：`mkinitramfs` 流程

```make
USER_PROGS := user/hello.elf user/args.elf user/cat.elf user/ls.elf user/exec.elf \
              user/malloc-test.elf user/crash.elf user/float.elf
INITRAMFS_SRCS := user/motd.txt tools/mkinitramfs.py
OBJS := ... vfs.o initramfs.o initramfs_data.o user_elf.o kernel.o

$(USER_STAMP): $(USER_SRCS)
	$(MAKE) -C user
	touch $@

$(USER_PROGS): $(USER_STAMP)
	@test -f $@ || $(MAKE) -C user

    # P7 兜底数组
user_elf.stamp: $(USER_PROGS) tools/regen_user.py
	python3 tools/regen_user.py
	touch $@

    # P8 主路径：cpio 归档
initramfs_data.stamp: $(USER_PROGS) $(INITRAMFS_SRCS)
	python3 tools/mkinitramfs.py
	touch $@

$(OBJS): user_elf.h initramfs_data.h
```

- 两套嵌入同时保留：`initramfs` 是主路径；`user_elf` 是 exec 的回退来源。
- `$(OBJS): ...headers` 保证并行 make 时，`proc.c/kernel.c` 不会先于生成头文件编译。
- stamp 避免每次 make 都重跑 Python 打包/重链内核。

### 9.2 `tools/mkinitramfs.py`：调用真实 `cpio -o -H newc`

```python
BUILD = ROOT / ".initramfs_root"
names = []
for name, elf in PROGRAMS:                 # bin/hello ... bin/float
    shutil.copyfile(ELF, BUILD / "bin" / name)
    names.append(f"bin/{name}")
shutil.copyfile(ROOT / "user/motd.txt", BUILD / "motd.txt")
names.append("motd.txt")

    # /INDEX：给 ls 用的条目清单（P8 无 readdir）
(BUILD / "INDEX").write_text("".join("/" + n + "\n" for n in sorted(names)))
names.append("INDEX")

proc = subprocess.run(["cpio", "-o", "-H", "newc"], cwd=BUILD,
                      input=("\n".join(names) + "\n").encode("ascii"),
                      stdout=subprocess.PIPE, stderr=subprocess.PIPE)
data = proc.stdout
c_lines = ["const unsigned char initramfs_cpio[] = {"
           + ",".join(hex(b) for b in data) + "};",
           f"const unsigned int initramfs_cpio_len = {len(data)};"]
```

- 用真实 `cpio`（bsdcpio 3.5 支持 `-H newc`），而不是自己造格式——
  解析器因此能与通用工具互验。
- 归档名是相对的 `bin/hello`；内核 `initramfs_lookup` 负责容忍 `/bin/hello`。
- **注意**：`cpio` 输出是二进制，Python 必须用 bytes 管道（`text=False`），
  否则会把字节当文本解码而损坏归档（本脚本已用 `encode()/stdout.buffer` 处理）。
- 临时目录 `.initramfs_root` 打包后删除，避免污染工作区。

### 9.3 `tools/regen_user.py`：回退数组扩到 8 个程序

```python
ENTRIES = [
    ("hello",       "user/hello.elf",       "hello"),
    ("args",        "user/args.elf",        "args"),
    ("cat",         "user/cat.elf",         "cat"),
    ("ls",          "user/ls.elf",          "ls"),
    ("exec",        "user/exec.elf",        "exec"),
    ("malloc_test", "user/malloc-test.elf", "malloc-test"),
    ("crash",       "user/crash.elf",       "crash"),
    ("float",       "user/float.elf",       "float"),
]
```

- C 标识符不能带 `-`（`malloc-test` → `prog_malloc_test`）；
  exec 查找名仍是 `malloc-test`（见 `find_prog`）。

---

## 10. `user/Makefile`：演示程序列表

```make
PROGS := hello.elf args.elf cat.elf ls.elf exec.elf malloc-test.elf crash.elf float.elf
```

- 其余构建规则沿用 P7：`libmini.a` + 每程序 `main.o` 静态链接。
- 新增 `cat/ls/exec` 只依赖 libmini 的 `open/read/write/fstat`，无需改库的构建方式。

---

## 11. 用户侧 libmini：文件 I/O 与 isatty

### 11.1 `user/mini.h`：编号、stat、原型

```c
#define SYS_OPEN    56
#define SYS_CLOSE   57
#define SYS_LSEEK   62
#define SYS_READ    63
#define SYS_FSTAT   80

#define O_RDONLY 0
#define O_WRONLY 1
#define SEEK_SET 0
#define SEEK_CUR 1
#define SEEK_END 2

struct stat {
    unsigned long st_mode;   /* 类型 + 权限：S_IFCHR/S_IFREG */
    unsigned long st_size;   /* 常规文件字节数 */
};
#define S_IFMT  0170000UL
#define S_IFCHR 0020000UL
#define S_IFREG 0100000UL

int open(const char *path, int flags);
long read(int fd, void *buf, size_t count);
int close(int fd);
long lseek(int fd, long offset, int whence);
int fstat(int fd, struct stat *st);
int isatty(int fd);
```

- `struct stat` 只保留两个字段，且布局必须与内核 `struct kstat` 完全一致
  （两个 `unsigned long`），否则 `copy_to_user` 后用户读到错位数据。
- `O_*`/`SEEK_*` 的值与内核 `vfs.h` 一一对应；这是用户/内核 ABI 的一部分。

### 11.2 `user/mini_syscall.c`：wrapper + isatty

```c
int open(const char *path, int flags) {
    return (int)set_errno(syscall(SYS_OPEN, (long)path, (long)flags, 0, 0));
}
long read(int fd, void *buf, size_t count) {
    return set_errno(syscall(SYS_READ, (long)fd, (long)buf, (long)count, 0));
}
int fstat(int fd, struct stat *st) {
    return (int)set_errno(syscall(SYS_FSTAT, (long)fd, (long)st, 0, 0));
}

int isatty(int fd) {
    struct stat st;
    if (fstat(fd, &st) < 0) return 0;
    return (st.st_mode & S_IFMT) == S_IFCHR;   /* 字符设备 → tty */
}
```

- 继续沿用 P7 的 errno 契约：失败 `errno=-ret; return -1`。
- `isatty` 本身不是系统调用，而是 libc 用 `fstat` 组合出来的；
  console 的 mode 是 `S_IFCHR|0666`，所以 `isatty(1)==1`。

---

## 12. 演示程序

### 12.1 `user/cat.c`：open/read/write/fstat/close

```c
int fd = open(path, O_RDONLY);
if (fd < 0) { printf("cat: open %s failed errno=%d\n", path, errno); ... }

struct stat st;
if (fstat(fd, &st) == 0)
    printf("cat: %s size=%u mode=0x%x isatty=%d\n",
           path, (unsigned)st.st_size, (unsigned)st.st_mode, isatty(fd));

char buf[64];
long n;
while ((n = read(fd, buf, sizeof(buf))) > 0)
    write(1, buf, (size_t)n);
close(fd);
```

- 文件内容是构建期打包的 `/motd.txt`，证明数据也来自归档而不是内核源码。
- `fstat` 报告 size=180、mode=0x8124（`S_IFREG|0444`）、isatty=0。

### 12.2 `user/ls.c`：枚举归档条目

```c
int fd = open("/INDEX", O_RDONLY);
...
char buf[128];
long n;
while ((n = read(fd, buf, sizeof(buf))) > 0)
    write(1, buf, (size_t)n);
close(fd);
```

- P8 的系统调用面没有 `readdir/getdents`（不在本 phase 范围）；
  构建脚本生成伪文件 `/INDEX` 列出所有路径，ls 读它模拟目录枚举。
- 这是**明确的教学简化**：真实 VFS 需要目录项/readdir，留到后续 phase。

### 12.3 `user/exec.c`：exec-from-path

```c
printf("[exec] pid=%d about to execve(\"/bin/hello\")\n", getpid());

char name0[] = "hello";
char name1[] = "from-exec";
char *newargv[] = { name0, name1, 0 };
int r = execve("/bin/hello", newargv, 0);

printf("[exec] execve failed r=%d errno=%d\n", r, errno);
```

- 成功后本进程镜像被 `/bin/hello` 替换，输出 `hello: argv[1]=from-exec`；
  失败分支只用于诊断（正常不应出现）。

### 12.4 `user/args.c`：errno、isatty 与 fork 的 fd 语义

```c
printf("args: isatty(1)=%d (expect 1)\n", isatty(1));

int fd = open("/motd.txt", O_RDONLY);
if (fd >= 0) {
    long p = fork();
    if (p == 0) {                        /* 子进程：读 4 字节后 close */
        char b[8];
        long n = read(fd, b, 4);
        printf("args: child read n=%d\n", (int)n);
        close(fd);
        exit(0);
    } else {                             /* 父进程：wait 后 fd 仍有效 */
        int st = 0;
        wait(&st);
        char b[8];
        long n = read(fd, b, 4);
        printf("args: parent fd after child close n=%d (expect 4)\n", (int)n);
        close(fd);
    }
}
```

- 子进程 `close(fd)` 只把 file 对象引用计数 -1；父进程的 fd 仍指向同一对象、
  仍可读——验证"fd 表复制 + file 对象共享"的语义。

---

## 13. 编译与运行

### Windows (PowerShell / CMD)
```powershell
# 在 phase8 目录
make
qemu-system-aarch64 -M virt -cpu cortex-a53 -nographic -kernel kernel.bin
```

### macOS / Linux
```bash
# 在 phase8 目录
make
qemu-system-aarch64 -M virt -cpu cortex-a53 -nographic -kernel kernel.bin &
QPID=$!; sleep 10; kill $QPID
```

单独重建用户程序 / 归档：
```bash
make -C user          # 只编译 libmini.a 与演示 ELF
make regen-initramfs  # 重新跑 cpio 打包并生成 initramfs_data.c/h
make                  # 重链内核
```

> 依赖：`cpio`（macOS 自带 bsdcpio；Windows 可用 WSL/Git-Bash 或 cygwin 的 cpio）。

调试：
```bash
make qemugdb          # QEMU 停住，GDB stub 监听 :1234
```

---

## 14. 真实 QEMU 输出（`make && qemu`，节选）

```
Hello GeOS Phase 8!
mm: RAM [0x40000000 - 0x48000000] size=128 MB
mm: kernel_end=0x402f6000 free_pages=32010
mmu: enabled (identity map RAM + UART)
heap: ready
initramfs: 9 files
  [initramfs] /bin/hello (22096 bytes)
  [initramfs] /bin/args (23872 bytes)
  [initramfs] /bin/cat (22760 bytes)
  [initramfs] /bin/ls (22416 bytes)
  [initramfs] /bin/exec (22288 bytes)
  [initramfs] /bin/crash (21776 bytes)
  [initramfs] /bin/float (26400 bytes)
  [initramfs] /motd.txt (180 bytes)
  [initramfs] /INDEX (80 bytes)
elf: load vaddr=0x400000 filesz=5291 memsz=5300
...
VFS demo processes created
initramfs + VFS ready
hello: argc=2
hello: argv[0]=hello
hello: argv[1]=libmini
hello: strlen("GeOS")=4
args: argc=3
args: strcmp=0 strncmp=1
args: memmove result=ababcd
args: bad write ret=-1 errno=14 (expect -1/14)
args: fmt d=-42 u=3000000000 x=beef p=0x1234 c=Z %
args: snprintf n=16 s=00000abc-toolon (n 为未截断长度)
args: isatty(1)=1 (expect 1)
args: child read n=4
args: parent fd after child close n=4 (expect 4)
cat: /motd.txt size=180 mode=0x8124 isatty=0
Welcome to GeOS Phase 8 initramfs!
This file is stored inside the cpio archive as /motd.txt,
and read at runtime via open/read/write/fstat — not compiled into the kernel source.
cat: done
ls: initramfs entries
/bin/args
/bin/cat
/bin/crash
/bin/exec
/bin/float
/bin/hello
/bin/ls
/motd.txt
ls: done
[exec] pid=5 about to execve("/bin/hello")
elf: load vaddr=0x400000 filesz=5291 memsz=5300
hello: argc=2
hello: argv[0]=hello
hello: argv[1]=from-exec
[crash] pid=6 about to deref NULL...
!!! User fault PID=6 PC=0x400030 FAR=0x0 EC=0x24 !!!
!!! killing process 6, kernel keeps running
[float] pid=7 seed=1 acc0=2
[float] pid=8 seed=2 acc0=3
```

对照验收：
- `initramfs: 9 files` 与 `cpio -t` 的条目/大小一致（任务 3.2）；
- `cat` 读出 `/motd.txt` 全部内容，`fstat` 报 size/mode（任务 5.1/5.3）；
- `ls` 列出 `/INDEX` 的全部路径（任务 5.1）；
- `args` 的 `parent fd after child close n=4` 证明 fork fd 视图独立、file 对象共享（任务 1.2）；
- `exec` 输出 `argv[1]=from-exec` 证明 exec-from-path（任务 4.1）；
- 无 initramfs 的对照运行（临时把 `initramfs_data.c` 置空）会打印
  `initramfs: none (fallback to embedded programs)`，各演示仍从嵌入数组启动（任务 4.2）。

---

## 15. 已知限制

- initramfs **只读**：写打开返回 `-EROFS`；没有回写、没有持久化。
- 没有目录层级/权限检查/挂载/缓存；路径是扁平字符串精确匹配（不支持 `.`/`..`）。
- 无 `readdir/getdents`；`ls` 依赖构建期生成的 `/INDEX`。
- fd 表固定 16 项；`fork` 共享 `file` 对象（无 `O_CLOEXEC`、无 `dup`）。
- `fstat` 只填 `st_mode/st_size`；`stat` 结构不是完整 POSIX 布局。
- 用户 ELF 嵌入含调试节，内核镜像变大（教学可读性优先）。
