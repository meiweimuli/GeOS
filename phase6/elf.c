    /* elf.c — 极简 ELF64 加载器（教学版，仅处理 PT_LOAD）
      Phase 6 修复：① 越界检查（data_len 防读越镜像数组）；
      ② 支持非页对齐的 p_vaddr/p_offset（正确把文件字节摆到页内偏移）。 */
#include "elf.h"
#include "mm.h"
#include "kprintf.h"

struct elfhdr {
    unsigned char e_ident[16];
    unsigned short e_type;
    unsigned short e_machine;
    unsigned int e_version;
    unsigned long e_entry;
    unsigned long e_phoff;
    unsigned long e_shoff;
    unsigned int e_flags;
    unsigned short e_ehsize;
    unsigned short e_phentsize;
    unsigned short e_phnum;
    unsigned short e_shentsize;
    unsigned short e_shnum;
    unsigned short e_shstrndx;
} __attribute__((packed));

struct phdr {
    unsigned int p_type;
    unsigned int p_flags;
    unsigned long p_offset;
    unsigned long p_vaddr;
    unsigned long p_paddr;
    unsigned long p_filesz;
    unsigned long p_memsz;
    unsigned long p_align;
} __attribute__((packed));

#define PT_LOAD 1

int elf_load(unsigned long *pg_dir, const unsigned char *elf_data,
             unsigned long data_len, unsigned long *entry) {
    struct elfhdr *eh = (struct elfhdr *)elf_data;
    if (eh->e_ident[0] != 0x7f || eh->e_ident[1] != 'E' || eh->e_ident[2] != 'L' || eh->e_ident[3] != 'F') {
        /* 不是 ELF 幻数：Phase 6 起用户程序一律由 gcc 编译为 ELF，非 ELF 直接拒绝 */
        return -1;
    }
    /* 越界检查：头部与程序头表必须完整落在镜像数组内 */
    if (data_len < sizeof(struct elfhdr)) return -1;
    if (eh->e_phoff > data_len || eh->e_phnum > (data_len - eh->e_phoff) / eh->e_phentsize)
        return -1;

    *entry = eh->e_entry;
    struct phdr *ph = (struct phdr *)(elf_data + eh->e_phoff);
    for (int i = 0; i < eh->e_phnum; i++) {
        if (ph[i].p_type != PT_LOAD) continue;
        unsigned long vaddr = ph[i].p_vaddr;
        unsigned long memsz = ph[i].p_memsz;
        unsigned long filesz = ph[i].p_filesz;
        unsigned long offset = ph[i].p_offset;
        /* 越界检查：文件区间 [offset, offset+filesz) 必须在镜像数组内，且不溢出 */
        if (offset > data_len || filesz > data_len - offset) return -1;
        /* 按页分配并映射。用"页基址"映射、按"页内偏移"拷贝，支持非对齐段 */
        for (unsigned long off = 0; off < memsz; off += 4096) {
            unsigned long va = vaddr + off;         /* 段内游标（首页可能不对齐） */
            unsigned long page = va & ~0xFFFUL;     /* 本页虚拟基址 */
            unsigned long paddr = alloc_page();
            if (!paddr) return -1;
            map_page(pg_dir, page, paddr, (1UL<<6));  /* EL0 RW */
            /* 计算本页与"文件内容"的重叠区间 [lo, hi)：文件字节对应 VA [p_vaddr, p_vaddr+filesz) */
            unsigned long lo = va;
            unsigned long hi = va + 4096;
            if (hi > vaddr + memsz) hi = vaddr + memsz;
            if (hi > vaddr + filesz) hi = vaddr + filesz;
            if (lo < hi) {
                /* 本页内第 (lo-page) 字节 ← 文件里第 (offset + lo - vaddr) 字节 */
                for (unsigned long k = 0; k < hi - lo; k++)
                    ((volatile unsigned char *)paddr)[(lo - page) + k] =
                        elf_data[offset + (lo - vaddr) + k];
            }
            /* hi..memsz 的剩余区保持零（alloc_page 已清零），满足 .bss 语义 */
        }
        kprintf("elf: load vaddr=0x%x filesz=%d memsz=%d\n", vaddr, (int)filesz, (int)memsz);
    }
    return 0;
}
