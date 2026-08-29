    /* elf.c — 极简 ELF64 加载器（教学版，仅处理 PT_LOAD） */
#include "elf.h"
#include "mm.h"
#include "kprintf.h"
#include "user_elf.h"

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

int elf_load(unsigned long *pg_dir, const unsigned char *elf_data, unsigned long *entry) {
    struct elfhdr *eh = (struct elfhdr *)elf_data;
    if (eh->e_ident[0] != 0x7f || eh->e_ident[1] != 'E' || eh->e_ident[2] != 'L' || eh->e_ident[3] != 'F') {
        /* 非 ELF，按扁平二进制处理：直接映射到 0x400000 */
        extern unsigned int user2_elf_len;
        unsigned long paddr = alloc_page();
        if (!paddr) return -1;
        map_page(pg_dir, 0x400000, paddr, (1UL<<6));
        for (unsigned int i = 0; i < user2_elf_len; i++) ((volatile unsigned char *)paddr)[i] = elf_data[i];
        *entry = 0x400000;
        return 0;
    }
    *entry = eh->e_entry;
    struct phdr *ph = (struct phdr *)(elf_data + eh->e_phoff);
    for (int i = 0; i < eh->e_phnum; i++) {
        if (ph[i].p_type != PT_LOAD) continue;
        unsigned long vaddr = ph[i].p_vaddr;
        unsigned long memsz = ph[i].p_memsz;
        unsigned long filesz = ph[i].p_filesz;
        unsigned long offset = ph[i].p_offset;
        /* 按页分配并映射 */
        for (unsigned long off = 0; off < memsz; off += 4096) {
            unsigned long paddr = alloc_page();
            if (!paddr) return -1;
            map_page(pg_dir, vaddr + off, paddr, (1UL<<6));  /* EL0 RW */
            /* 复制文件内容 */
            unsigned long copy_off = off;
            unsigned long copy_len = 4096;
            if (copy_off < filesz) {
                if (copy_off + copy_len > filesz) copy_len = filesz - copy_off;
                for (unsigned long k = 0; k < copy_len; k++)
                    ((volatile unsigned char *)paddr)[k] = elf_data[offset + copy_off + k];
            }
        }
        kprintf("elf: load vaddr=0x%x filesz=%d memsz=%d\n", vaddr, (int)filesz, (int)memsz);
    }
    return 0;
}