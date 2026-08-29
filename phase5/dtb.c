    /* dtb.c — 设备树（Flattened Device Tree）最小解析
   教学要点：ARM 没有"固定内存布局"，内存多大、设备在哪，
   都写在这棵由 QEMU/固件传进来的"设备树"里。内核启动时要自己解析。 */

#include "dtb.h"
#include "kprintf.h"

    /* FDT 头部（大端存储） */
struct fdt_header {
    unsigned int magic;              /* 0xd00dfeed */
    unsigned int totalsize;
    unsigned int off_dt_struct;
    unsigned int off_dt_strings;
    unsigned int off_mem_rsvmap;
    unsigned int version;
    unsigned int last_comp_version;
    unsigned int boot_cpuid_phys;
    unsigned int size_dt_strings;
    unsigned int size_dt_struct;
};

    /* 2MB 静态缓冲：用于在页分配器清零前把 DTB 搬到安全区
   若 DTB 留在原地（例如 0x44000000），后续 alloc_page 会把该页当空闲页清零覆盖 */
#define DTB_MAX_SIZE (2 << 20)
static char dtb_copy[DTB_MAX_SIZE] __attribute__((aligned(8)));

    /* 大端转主机字节序（ARM64 小端，但 FDT 规定大端） */
static unsigned int be32(unsigned int x) {
    return __builtin_bswap32(x);
}
static unsigned long be64_from_two(unsigned int hi, unsigned int lo) {
    return ((unsigned long)be32(hi) << 32) | be32(lo);
}

    /* 字符串比较（不依赖 libc） */
static int str_eq(const char *a, const char *b) {
    while (*a && *b) { if (*a != *b) return 0; a++; b++; }
    return *a == *b;
}
static int str_startswith(const char *s, const char *pre) {
    while (*pre) { if (*s != *pre) return 0; s++; pre++; }
    return 1;
}

void dtb_dump_header(unsigned long paddr) {
    struct fdt_header *h = (struct fdt_header *)paddr;
    kprintf("DTB header: magic=0x%x totalsize=%d\n", be32(h->magic), be32(h->totalsize));
    kprintf("  off_struct=%d off_strings=%d\n", be32(h->off_dt_struct), be32(h->off_dt_strings));
}

    /* dtb_relocate：把 DTB 从 QEMU 传入的原地址拷贝到 dtb_copy 安全区
   返回新的 DTB 地址；若原 DTB 非法或过大则截断拷贝 */
unsigned long dtb_relocate(unsigned long src) {
    struct fdt_header *h = (struct fdt_header *)src;
    if (be32(h->magic) != 0xd00dfeed) {
        return src; /* 非法 DTB，不搬运 */
    }
    unsigned int sz = be32(h->totalsize);
    if (sz > DTB_MAX_SIZE) sz = DTB_MAX_SIZE;
    char *d = dtb_copy;
    char *s = (char *)src;
    for (unsigned int i = 0; i < sz; i++) d[i] = s[i];
    return (unsigned long)dtb_copy;
}

int dtb_get_memory(unsigned long dtb_paddr, unsigned long *out_base, unsigned long *out_size) {
    struct fdt_header *h = (struct fdt_header *)dtb_paddr;
    if (be32(h->magic) != 0xd00dfeed) return -1;

    unsigned int off_struct  = be32(h->off_dt_struct);
    unsigned int off_strings = be32(h->off_dt_strings);
    unsigned char *p = (unsigned char *)dtb_paddr + off_struct;
    unsigned char *strings = (unsigned char *)dtb_paddr + off_strings;

    /* FDT 结构块是一串 token（大端 32 位）
       token: 0x1=BEGIN_NODE, 0x2=END_NODE, 0x3=PROP, 0x4=NOP, 0x9=END */
    const char *cur_node = "";
    while (1) {
        unsigned int tok = be32(*(unsigned int *)p); p += 4;
        if (tok == 0x1) { /* BEGIN_NODE */
            cur_node = (const char *)p;
            /* 跳过节点名字符串（含 \0，4 字节对齐） */
            while (*p) p++;
            p++; /* 跳过 \0 */
            /* 对齐到 4 字节 */
            p = (unsigned char *)(((unsigned long)p + 3) & ~3UL);
        } else if (tok == 0x2) { /* END_NODE */
            cur_node = "";
        } else if (tok == 0x3) { /* PROP */
            unsigned int len = be32(*(unsigned int *)p); p += 4;
            unsigned int nameoff = be32(*(unsigned int *)p); p += 4;
            const char *name = (const char *)(strings + nameoff);
            unsigned char *val = p;
            /* 只关心 memory 节点的 reg 属性 */
            if (str_startswith(cur_node, "memory") && str_eq(name, "reg")) {
                /* QEMU virt: #address-cells=2, #size-cells=2，reg = [addr_hi, addr_lo, size_hi, size_lo] */
                unsigned int *cells = (unsigned int *)val;
                unsigned long base, size;
                if (len == 16) { /* 2+2 单元格 */
                    base = be64_from_two(cells[0], cells[1]);
                    size = be64_from_two(cells[2], cells[3]);
                } else if (len == 8) { /* 1+1 单元格（32 位） */
                    base = be32(cells[0]);
                    size = be32(cells[1]);
                } else {
                    /* 兜底：取前两个 32 位大端组合 */
                    base = be32(cells[0]);
                    size = be32(cells[1]);
                }
                *out_base = base;
                *out_size = size;
                return 0;
            }
            /* 跳过属性值（4 字节对齐） */
            p += (len + 3) & ~3;
        } else if (tok == 0x4) {
            continue; /* NOP */
        } else if (tok == 0x9) {
            break; /* END */
        } else {
            break; /* 未知 token */
        }
    }
    return -1; /* 未找到 */
}