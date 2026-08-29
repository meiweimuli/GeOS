## 1. user/ 构建体系

- [ ] 1.1 从 phase6 拷贝为 phase7，新增 `user/` 子目录（crt0.S/libc 源/演示程序/`user.ld`/`Makefile`）；验证：`make` 产出内核 bin 与全部演示 bin。
- [ ] 1.2 `user.ld`：`.text` 置 0x400000，暴露 `__bss_start/__bss_end`，栈/堆区在数据之后；验证：`nm` 能见符号且地址正确。
- [ ] 1.3 构建流程：crt0 + libc → `libmini.a`；每演示程序 `crt0+libmini+main` → elf → bin → 合并 `user_elf.h/c`；验证：演示程序被嵌入内核且 exec 可加载。

## 2. crt0 与 syscall 层

- [ ] 2.1 `mini_crt0.S`：读 argc/argv → 清 BSS → `main` → `exit`；验证：hello 打印 argc/argv 正确。
- [ ] 2.2 `mini_syscall.S` + `mini_syscall.c`：通用 `syscall()` + write/brk/getpid/exit（kill 可后补）wrapper，负 errno 映射到 errno；验证：失败调用 errno 正确、返回 -1。

## 3. 字符串

- [ ] 3.1 `mini_string.c`：strlen/strcmp/strncmp/strcpy/memcpy/memset/memmove；验证：与标准语义一致的演示断言通过。

## 4. stdio 最小

- [ ] 4.1 `mini_stdio.c`：vsnprintf/snprintf/printf/puts/putchar（`%d%u%x%p%s%c%%`、宽度截断）；验证：混合格式打印正确。

## 5. stdlib 最小

- [ ] 5.1 `mini_stdlib.c`：malloc/free/calloc/realloc（brk 空闲链表，8B 对齐）、atoi、exit、abort；验证：反复分配/释放无越界、无泄漏。

## 6. 演示程序与文档

- [ ] 6.1 演示程序：hello.c（printf+argv）、malloc-test.c、crash.c、float.c、args.c——全走 libc 无裸 syscall；验证：QEMU 全跑通。
- [ ] 6.2 演示发现内核缺口（如 kill/abort）时小补 syscall 并记录；验证：补后演示程序行为正确。
- [ ] 6.3 撰写 `phase7.md`：差异表 + libc 每个文件逐行中文讲解 + Windows/macOS 运行命令 + 真实 QEMU 输出。**硬指标验收（对照 AGENTS.md，全部满足才可勾选）**：① 用 `diff -rq phase6/ phase7/`（排除 kernel.bin 与构建产物）列出本 phase 新增/修改文件清单；② 统计 phase7.md 中讲解代码块数（` ```c ` 围栏数）≥ 清单文件数；③ 清单中每个文件在 phase7.md 都有对应讲解代码块（逐一对照）；④ 每个讲解为中文逐行注释，解释"做什么/为什么"，非复述代码；⑤ `make && qemu` 实测输出与文档记录一致。
- [ ] 6.4 更新 `KNOWLEDGE.md`（通用知识定位：写机制原理，不写 GeOS 实现细节——实现讲解归 phase7.md）：新增"用户侧 C 库"词条（crt0 启动职责、libc 与 syscall 的分工与 errno 契约、printf 格式化实现要点、malloc 空闲链表算法、string 惯用法——原理层），标注 `file:line` 回查源码；登记进第 9 章阅读路线表；验证：词条为原理层通用知识，file:line 回查成立。
