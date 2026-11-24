    /* vfs.h — 极简虚拟文件系统（VFS）
      Phase 8：用"文件对象 + ops 表"统一屏蔽 console 设备与 initramfs 常规文件，
      每进程一张 fd 表（0/1/2 = console）。只读文件系统。 */
#pragma once

#include "initramfs.h"

#define MAX_FD 16               /* 每进程 fd 表长度（fd0..fd15） */

    /* open flags：本阶段只区分只读/只写；写打开归档文件返回 -EROFS */
#define VFS_O_RDONLY 0
#define VFS_O_WRONLY 1

    /* lseek whence（与 POSIX 值一致） */
#define VFS_SEEK_SET 0
#define VFS_SEEK_CUR 1
#define VFS_SEEK_END 2

    /* fstat 的 st_mode：类型位 + 权限位（与 POSIX 的 S_IF* 编码一致） */
#define VFS_S_IFMT  0170000
#define VFS_S_IFCHR 0020000     /* 字符设备（console） */
#define VFS_S_IFREG 0100000     /* 常规文件（initramfs 条目） */

    /* 文件对象类型，用于决定 close/fork 的释放策略 */
#define FILE_CONSOLE 1
#define FILE_REG     2

struct file;

    /* fstat 返回给用户的最小元数据（两字段，与用户侧 struct stat 布局一致） */
struct kstat {
    unsigned long st_mode;      /* 文件类型 + 权限 */
    unsigned long st_size;      /* 常规文件字节数；字符设备为 0 */
};

    /* 后端操作表：VFS 层只认这张表，不关心背后是设备还是归档文件。
       返回值为字节数/新偏移，失败返回负 errno。 */
struct file_ops {
    int  (*read)(struct file *f, void *buf, int len);
    int  (*write)(struct file *f, const void *buf, int len);
    long (*lseek)(struct file *f, long off, int whence);
    int  (*fstat)(struct file *f, struct kstat *st);
};

    /* 文件对象：pos 是每个"打开实例"独立的读写游标；
       data/size 指向 initramfs 里的只读字节；refs 供 fork 共享 file 对象时计数。 */
struct file {
    int                 type;   /* FILE_CONSOLE / FILE_REG */
    int                 refs;   /* 引用计数（console 静态对象不用） */
    unsigned int        size;   /* 文件长度（常规文件） */
    long                pos;    /* 当前读写偏移 */
    const unsigned char *data;  /* 文件数据（initramfs 内） */
    const struct file_ops *ops; /* 后端操作表 */
};

    /* 按路径打开：flags 含写 → *err=-EROFS；不存在 → *err=-ENOENT。
       成功返回新 file 对象（refs=1）。 */
struct file *vfs_open_file(const char *path, int flags, int *err);

    /* 引用计数：fork 共享 file 对象时 +1；close 时 -1，归零才 kfree。 */
void vfs_file_get(struct file *f);
void vfs_file_put(struct file *f);

    /* fd 表管理（每进程一份，proc.h 的 task_struct.fd 指向同一组接口） */
void vfs_fd_init(struct file **fds);                       /* 清空 + fd0/1/2=console */
void vfs_fd_fork(struct file **dst, struct file **src);    /* 复制视图并增加引用 */
void vfs_fd_close_all(struct file **fds);                  /* 进程回收时关闭全部 */
struct file *vfs_fd_get(struct file **fds, int fd);        /* 取 fd 对应对象（无效=0） */
int vfs_fd_install(struct file **fds, struct file *f);     /* 找空槽装 fd（无空=-EMFILE） */
int vfs_fd_close(struct file **fds, int fd);               /* 关闭单个 fd */
