#pragma once
    /* elf.h — 极简 ELF64 解析（仅 PT_LOAD）
      Phase 10：不再现场分配页，而是把每个 4KB 页记录进 pending 数组，
      首次访问时由缺页服务（demand paging）分配并填充。 */

#include "mm.h"

int elf_load(unsigned long *pg_dir, const unsigned char *elf_data,
             unsigned long data_len, unsigned long *entry,
             struct pending_page *pending, int max_pending, int *npending);
