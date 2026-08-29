#pragma once
    /* elf.h — 极简 ELF64 解析（仅 PT_LOAD） */

int elf_load(unsigned long *pg_dir, const unsigned char *elf_data, unsigned long *entry);