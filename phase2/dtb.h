#pragma once
    /* dtb.h — 设备树（FDT）最小解析：只取 /memory 的基址与大小 */

    /* 从 dtb 物理地址中解析内存范围 */
    /* 成功返回 0，失败返回 -1 */
int dtb_get_memory(unsigned long dtb_paddr, unsigned long *out_base, unsigned long *out_size);

    /* 打印 dtb 头部信息（调试用） */
void dtb_dump_header(unsigned long dtb_paddr);

    /* 把 DTB 搬到内核 .bss 的 2MB 安全区，返回新地址 */
unsigned long dtb_relocate(unsigned long src);