    /* vfs.c — 文件对象、console/常规文件 ops、每进程 fd 表
      设计（D1）：VFS 层只调用 file_ops；console 与 initramfs 文件各自实现，
      上层 open/read/write/lseek/fstat 完全同构。 */
#include "vfs.h"
#include "uart.h"
#include "heap.h"
#include "syscall.h"     /* 负 errno 常量 */

    /* ---------- console（fd0/1/2）后端 ---------- */

    /* 读：阻塞取一个字符（串口输入）；本轮演示只保证语义成立 */
static int console_read(struct file *f, void *buf, int len) {
    (void)f;
    if (len <= 0) return 0;
    ((char *)buf)[0] = uart_getchar();
    return 1;
}

    /* 写：逐字节送 PL011；成功返回写入字节数 */
static int console_write(struct file *f, const void *buf, int len) {
    (void)f;
    const char *p = (const char *)buf;
    for (int i = 0; i < len; i++) uart_putchar(p[i]);
    return len;
}

    /* 字符设备不可寻址：POSIX 约定返回 -ESPIPE */
static long console_lseek(struct file *f, long off, int whence) {
    (void)f; (void)off; (void)whence;
    return -ESPIPE;
}

    /* fstat：字符设备 mode（isatty 据此判断），size=0 */
static int console_fstat(struct file *f, struct kstat *st) {
    (void)f;
    st->st_mode = VFS_S_IFCHR | 0666;   /* 字符设备 + rw-rw-rw- */
    st->st_size = 0;
    return 0;
}

static const struct file_ops console_ops = {
    .read = console_read, .write = console_write,
    .lseek = console_lseek, .fstat = console_fstat,
};

    /* fd0/1/2 共享同一个静态 console 对象：无状态（pos 不用），close 不释放 */
static struct file console_file = {
    .type = FILE_CONSOLE, .refs = 1, .size = 0, .pos = 0,
    .data = 0, .ops = &console_ops,
};

    /* ---------- initramfs 常规文件后端 ---------- */

    /* 读：从 pos 起最多 len 字节；到文件尾返回 0（POSIX read 语义） */
static int reg_read(struct file *f, void *buf, int len) {
    if (len <= 0) return 0;
    if (f->pos < 0 || (unsigned long)f->pos >= f->size) return 0;   /* 已到文件尾 */
    unsigned long avail = f->size - (unsigned long)f->pos;
    if ((unsigned long)len > avail) len = (int)avail;
    if (len == 0) return 0;
    for (int i = 0; i < len; i++) ((char *)buf)[i] = (char)f->data[f->pos + i];
    f->pos += len;
    return len;
}

    /* 写：initramfs 只读（设计 Non-Goal），统一 -EROFS */
static int reg_write(struct file *f, const void *buf, int len) {
    (void)f; (void)buf; (void)len;
    return -EROFS;
}

    /* lseek：SEEK_SET/CUR/END；允许越过文件尾（与 POSIX 一致），负偏移拒绝 */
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

    /* fstat：常规文件 mode + 长度 */
static int reg_fstat(struct file *f, struct kstat *st) {
    st->st_mode = VFS_S_IFREG | 0444;   /* 常规文件 + r--r--r-- */
    st->st_size = f->size;
    return 0;
}

static const struct file_ops reg_ops = {
    .read = reg_read, .write = reg_write,
    .lseek = reg_lseek, .fstat = reg_fstat,
};

    /* ---------- 打开 / 引用计数 ---------- */

struct file *vfs_open_file(const char *path, int flags, int *err) {
    *err = 0;
    if (flags & VFS_O_WRONLY) { *err = -EROFS; return 0; }  /* 归档只读 */
    const struct fs_entry *e = initramfs_lookup(path);
    if (!e) { *err = -ENOENT; return 0; }

    struct file *f = (struct file *)kmalloc(sizeof(struct file));
    if (!f) { *err = -ENOMEM; return 0; }
    f->type = FILE_REG;
    f->refs = 1;
    f->size = e->len;
    f->pos  = 0;
    f->data = e->data;
    f->ops  = &reg_ops;
    return f;
}

void vfs_file_get(struct file *f) {
    if (f && f->type != FILE_CONSOLE) f->refs++;
}

void vfs_file_put(struct file *f) {
    if (!f || f->type == FILE_CONSOLE) return;   /* 静态 console 对象不释放 */
    if (--f->refs <= 0) kfree(f);
}

    /* ---------- fd 表 ---------- */

void vfs_fd_init(struct file **fds) {
    for (int i = 0; i < MAX_FD; i++) fds[i] = 0;
    fds[0] = &console_file;   /* 标准输入 */
    fds[1] = &console_file;   /* 标准输出 */
    fds[2] = &console_file;   /* 标准错误 */
}

void vfs_fd_fork(struct file **dst, struct file **src) {
    for (int i = 0; i < MAX_FD; i++) {
        dst[i] = src[i];
        if (dst[i]) vfs_file_get(dst[i]);   /* 共享 file 对象：引用计数 +1 */
    }
}

void vfs_fd_close_all(struct file **fds) {
    for (int i = 0; i < MAX_FD; i++) {
        if (fds[i]) vfs_file_put(fds[i]);
        fds[i] = 0;
    }
}

struct file *vfs_fd_get(struct file **fds, int fd) {
    if (fd < 0 || fd >= MAX_FD) return 0;
    return fds[fd];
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
