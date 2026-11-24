#pragma once
    /* elf.h — 极简 ELF64 解析（仅 PT_LOAD）
      data_len 是镜像总长，用于越界检查（防止读到数组外）。 */

int elf_load(unsigned long *pg_dir, const unsigned char *elf_data,
             unsigned long data_len, unsigned long *entry);