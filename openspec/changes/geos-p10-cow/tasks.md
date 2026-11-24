## 1. 页元数据与引用计数

- [x] 1.1 新增 `struct page{int refcount}` + `mem_map[]` + `__pfn_to_page`/`__page_to_pfn`；`alloc_page` 置 refcount=1，`free_page` 断言 refcount==0；验证：分配/释放断言通过。
- [x] 1.2 `get_page(p)`/`put_page(p)`（put 到 0 才 free_page）；现有 `map_page`/`free_user_pgdir` 改走引用计数；验证：单进程建/毁地址空间无泄漏、无双 free。

## 2. COW fork

- [x] 2.1 定义 `PTE_COW (1UL<<55)`；`sys_fork` 改 COW：复制页表时用户可写页清 AP_RW + 置 PTE_COW + get_page；验证：fork 后父子共享只读页（`fstat` 式断言或打印页帧号相同）。
- [x] 2.2 保留 copied[] 回滚语义适配 COW（失败时 put_page 而非 free）；验证：分配失败回滚无泄漏。
- [x] 2.3 `free_user_pgdir` 改 refcount：遍历对每用户页 put_page；验证：父子先后退出，共享页在最后一个引用释放时才归还（打印 refcount 验证）。

## 3. 写缺页服务

- [x] 3.1 `handle_page_fault`：用户写缺页（EC 0x24 + PTE_COW）→ alloc_page + 拷贝 + 改可写 + 清 COW + put_page 共享页 + tlbi；返回后指令重放；验证：父子各自写共享初始页互不影响。
- [x] 3.2 不可解析缺页交 P9 信号/终止路径；验证：无 handler 的坏地址访问仍按 SIGSEGV 终止。

## 4. demand paging

- [x] 4.1 `elf_load` 改为只建映射记录（pending 数组：vaddr/file_off/len），不分配页；验证：加载后内存未分配（页计数显示未分配）。
- [x] 4.2 首访缺页（取指 EC 0x21 或数据 EC 0x24，映射记录存在）→ 分配页 + 拷贝（含零填充）+ 映射 + tlbi；验证：程序首条取指即触发缺页并正常执行。
- [x] 4.3 pending 记录随 exec 重建、随进程销毁回收；验证：反复 exec/fork 无泄漏。

## 5. 演示与文档

- [x] 5.1 COW 演示：fork 后父子写共享初始页各自私有；统计物理页节省量（COW 前后页数对比）；缺页计数打印；验证：QEMU 输出符合预期。
- [x] 5.2 撰写 `phase10.md`：差异表 + struct page/refcount/COW/写缺页/demand paging 每代码块逐行中文讲解 + Windows/macOS 运行命令 + 真实 QEMU 输出。**硬指标验收（对照 AGENTS.md，全部满足才可勾选）**：① 用 `diff -rq phase9/ phase10/`（排除 kernel.bin 与构建产物）列出本 phase 新增/修改文件清单；② 统计 phase10.md 中讲解代码块数（` ```c `/` ```.S ` 围栏数）≥ 清单文件数；③ 清单中每个文件在 phase10.md 都有对应讲解代码块（逐一对照）；④ 每个讲解为中文逐行注释，解释"做什么/为什么"，非复述代码；⑤ `make && qemu` 实测输出与文档记录一致。
- [x] 5.3 更新 `KNOWLEDGE.md`（通用知识定位：写机制原理，不写 GeOS 实现细节——实现讲解归 phase10.md）：在第 5 章补充"虚拟内存机制"词条（struct page 与引用计数、写时复制原理、按需调页原理、PTE 软件位用法、缺页处理流程——原理层），标注 `file:line` 回查源码；登记进第 9 章阅读路线表；验证：词条为原理层通用知识，file:line 回查成立。
