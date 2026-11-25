    /* initramfs.c — 解析 cpio newc 归档并构建扁平查找表
      newc 头部是 110 字节 ASCII：
        magic[6]="070701" + 13 个 8 字节十六进制字段（ino/mode/uid/gid/nlink/
        mtime/filesize/devmajor/devminor/rdevmajor/rdevminor/namesize/check）
      名字紧跟在头部后（namesize 含结尾 NUL），随后按 4 字节对齐放文件数据；
      下一个头部再从数据末尾按 4 字节对齐开始。以名字 "TRAILER!!!" 结束。 */
#include "initramfs.h"
#include "initramfs_data.h"

#define NEWC_MAGIC "070701"
#define NEWC_HDR   110                     /* 6 + 13*8 */

static struct fs_entry entries[FS_MAX_ENTRIES];
static int entry_count;

    /* 从 cpio 头部读一个 8 字符十六进制字段（不依赖 libc 的 strtol） */
static unsigned int hex8(const char *p) {
    unsigned int v = 0;
    for (int i = 0; i < 8; i++) {
        char c = p[i];
        unsigned int d;
        if (c >= '0' && c <= '9') d = (unsigned int)(c - '0');
        else if (c >= 'a' && c <= 'f') d = (unsigned int)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') d = (unsigned int)(c - 'A' + 10);
        else return 0;                     /* 非法字符：按 0 处理（后续长度检查会拒绝） */
        v = (v << 4) | d;
    }
    return v;
}

    /* 4 字节向上对齐（cpio newc 的名字与数据都以 4 字节边界开始） */
static unsigned int align4(unsigned int v) { return (v + 3u) & ~3u; }

    /* 字符串相等（不依赖 libc） */
static int name_eq(const char *a, const char *b) {
    while (*a && *b) { if (*a != *b) return 0; a++; b++; }
    return *a == *b;
}

int initramfs_init(const unsigned char *cpio, unsigned int size) {
    entry_count = 0;
    if (!cpio || size < NEWC_HDR) return -22;   /* -EINVAL：连一个头部都不够 */

    unsigned int off = 0;
    while (off + NEWC_HDR <= size) {
        const char *h = (const char *)(cpio + off);
        if (h[0] != '0' || h[1] != '7' || h[2] != '0' || h[3] != '7' ||
            h[4] != '0' || h[5] != '1') {
            return -22;                          /* 魔数不对：不是 newc 归档 */
        }

        unsigned int mode     = hex8(h + 14);    /* 文件类型/权限 */
        unsigned int filesize = hex8(h + 54);    /* 文件数据字节数 */
        unsigned int namesize = hex8(h + 94);    /* 名字长度（含 NUL） */

        unsigned int name_off = off + NEWC_HDR;
        if (namesize == 0 || name_off + namesize > size) return -22;
        const char *name = (const char *)(cpio + name_off);
        if (name[namesize - 1] != '\0') return -22;   /* 名字必须以 NUL 结尾 */

        if (name_eq(name, "TRAILER!!!")) break;       /* 归档结束 */

        unsigned int data_off = align4(name_off + namesize);
        if (data_off > size || filesize > size - data_off) return -22;

        /* 只收常规文件；目录/符号链接等（若归档里有）直接跳过 */
        if ((mode & 0170000u) == 0100000u && entry_count < FS_MAX_ENTRIES) {
            entries[entry_count].name = name;
            entries[entry_count].data = cpio + data_off;
            entries[entry_count].len  = filesize;
            entries[entry_count].mode = mode;
            entry_count++;
        }

        off = align4(data_off + filesize);            /* 下一个头部 */
    }
    return entry_count;
}

int initramfs_init_embedded(void) {
    return initramfs_init(initramfs_cpio, initramfs_cpio_len);
}

    /* 路径归一化比较：允许调用者写 "/bin/hello" 或 "bin/hello"。
       归档名本身不带前导斜杠（构建脚本用相对路径喂给 cpio）。 */
const struct fs_entry *initramfs_lookup(const char *path) {
    if (!path) return 0;
    const char *p = path;
    while (*p == '/') p++;                 /* 跳过任意前导 '/' */
    for (int i = 0; i < entry_count; i++) {
        const char *n = entries[i].name;
        while (*n == '/') n++;             /* 归档名也容忍前导 '/' */
        if (name_eq(p, n)) return &entries[i];
    }
    return 0;
}

int initramfs_count(void) { return entry_count; }

const struct fs_entry *initramfs_get(int index) {
    if (index < 0 || index >= entry_count) return 0;
    return &entries[index];
}
