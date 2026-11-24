    /* initramfs.h — 极简 initramfs（cpio newc）解析与查找
      Phase 8：把内核里嵌入的 cpio 归档展开成 name→(data,len) 表，
      供 VFS 的 open / execve 按路径查找。只读，不做目录层级。 */
#pragma once

#define FS_MAX_ENTRIES 32   /* 演示级上限：超过则忽略后续条目（编译期数组，无动态分配） */

    /* 一个归档条目：name 指向 cpio 内的 NUL 结尾字符串（不复制），
      data 指向 cpio 内的文件字节，len 为文件大小，mode 保留 cpio 的权限/类型位。 */
struct fs_entry {
    const char          *name;
    const unsigned char *data;
    unsigned int         len;
    unsigned int         mode;
};

    /* 解析 cpio newc 归档：成功返回解析到的文件条目数，失败返回负 errno。 */
int initramfs_init(const unsigned char *cpio, unsigned int size);

    /* 解析内核嵌入的归档（initramfs_data.c 提供字节数组） */
int initramfs_init_embedded(void);

    /* 按路径查找；path 可带或不带前导 '/'（归档内存的是 "bin/hello" 这类相对名）。
       找不到返回 0。 */
const struct fs_entry *initramfs_lookup(const char *path);

int initramfs_count(void);
const struct fs_entry *initramfs_get(int index);
