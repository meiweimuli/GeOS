    /* elf.c — 极简 ELF64 加载器（教学版，仅处理 PT_LOAD）
      Phase 10：从"eager 分配+拷贝"改为"只建 pending 映射记录"：
      每个 4KB 页记录 {vaddr, file_off, copy_len, dest_off}，
      首访缺页时再由 handle_page_fault 分配页并拷入文件字节（其余保持 0）。
      Phase 6 的越界检查与"非页对齐 p_vaddr/p_offset"处理继续保留。 */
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
             unsigned long data_len, unsigned long *entry,
             struct pending_page *pending, int max_pending, int *npending) {
    (void)pg_dir;                          /* 本阶段只记录，不建页表 */
    *npending = 0;

    struct elfhdr *eh = (struct elfhdr *)elf_data;
    if (eh->e_ident[0] != 0x7f || eh->e_ident[1] != 'E' || eh->e_ident[2] != 'L' || eh->e_ident[3] != 'F')
        return -1;                         /* 非 ELF 拒绝 */
    if (data_len < sizeof(struct elfhdr)) return -1;
    if (eh->e_phoff > data_len || eh->e_phnum > (data_len - eh->e_phoff) / eh->e_phentsize)
        return -1;                         /* 程序头表越界 */

    *entry = eh->e_entry;
    struct phdr *ph = (struct phdr *)(elf_data + eh->e_phoff);

    for (int i = 0; i < eh->e_phnum; i++) {
        if (ph[i].p_type != PT_LOAD) continue;

        unsigned long vaddr  = ph[i].p_vaddr;
        unsigned long memsz  = ph[i].p_memsz;
        unsigned long filesz = ph[i].p_filesz;
        unsigned long offset = ph[i].p_offset;

        if (offset > data_len || filesz > data_len - offset) return -1;

        /* 每 4KB 一页：记录该页"从镜像哪一段拷贝到页内哪个偏移"。
           页首可能是非对齐 p_vaddr，因此 dest_off 不一定是 0。 */
        unsigned long va_start = vaddr & ~0xFFFUL;
        unsigned long va_end   = vaddr + memsz;
        for (unsigned long va = va_start; va < va_end; va += PAGE_SIZE) {
            unsigned long lo = (va > vaddr) ? va : vaddr;          /* 页内有效起点 */
            unsigned long hi = va + PAGE_SIZE;
            if (hi > va_end) hi = va_end;

            unsigned long fhi = vaddr + filesz;                    /* 文件内容终点 */
            if (hi > fhi) hi = fhi;                                /* hi 之后是 .bss 零区 */
            if (hi < lo) hi = lo;

            if (*npending >= max_pending) return -1;

            /* 同一页可能被前一个段记录过：跳过重复（教学程序只有一个 PT_LOAD） */
            int dup = 0;
            for (int k = 0; k < *npending; k++)
                if (pending[k].vaddr == va) { dup = 1; break; }
            if (dup) continue;

            struct pending_page *pp = &pending[*npending];
            pp->vaddr    = va;
            pp->file_off = offset + (lo - vaddr);
            pp->copy_len = (unsigned int)(hi - lo);
            pp->dest_off = (unsigned int)(lo - va);
            pp->used     = 0;
            (*npending)++;
        }
        kprintf("elf: pending vaddr=0x%x filesz=%d memsz=%d\n",
                (int)vaddr, (int)filesz, (int)memsz);
    }
    return 0;
}
