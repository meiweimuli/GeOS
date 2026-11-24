## 1. VFS 内核层

- [x] 1.1 新增 `vfs.h/c`：`struct file`（type/pos/ops/data）、`struct file_ops`（read/write/lseek/fstat）；验证：结构体定义完整可编译。
- [x] 1.2 `task_struct` 增加 `struct file *fd[MAX_FD]`，`proc_init`/`thread_create_user`/`sys_fork` 初始化或复制 fd 表（fd0/1/2=console）；验证：fork 后父子各自 fd 视图独立。

## 2. 文件系统调用

- [x] 2.1 实现 `sys_open`（path 经 copy_from_user，查 VFS，无 → -ENOENT，O_WRONLY → -EROFS）；验证：open 存在/不存在路径分别成功与 -ENOENT。
- [x] 2.2 实现 `sys_read`/`sys_write`/`sys_close`/`sys_lseek`/`sys_fstat`（走 file_ops，fd 越界/未开 → -EBADF）；验证：read/write/close 全流程正确，fd 释放后可复用。
- [x] 2.3 六系统调用加入 `sys_call_table`，`mini.h` 同步；验证：越界 fd 返回 -EBADF 且内核不死。

## 3. initramfs

- [x] 3.1 新增 `initramfs.c`：解析 cpio newc（魔数 `070701`、头部字段、4 字节对齐），构建 `fs_entry` 数组（name/data/len）；验证：内核启动打印全部归档条目。
- [x] 3.2 用 `cpio` 命令生成含 `/bin/hello`、`/motd.txt` 的真实归档，经脚本转 `initramfs.h/c` 嵌入；验证：解析结果与 `cpio -t` 列表一致。

## 4. exec 接 VFS

- [x] 4.1 `sys_execve` 的 path 经 VFS 解析取得 ELF 字节源，`elf_load` 改为接受字节源；验证：`execve("/bin/hello", argv, envp)` 运行并打印参数。
- [x] 4.2 保留原嵌入数组作引导回退（initramfs 装载前）；验证：无 initramfs 时原路径仍可跑。

## 5. 演示程序与构建

- [x] 5.1 演示：hello.c、args.c、cat.c（open+read+write 读 /motd.txt）、ls.c（枚举 initramfs 条目）；验证：cat/ls 输出正确。
- [x] 5.2 Makefile 新增 `mkinitramfs`（程序+数据 → cpio → 嵌入），替代逐程序 user_elf 嵌入；验证：改数据文件后重建即反映。
- [x] 5.3 fstat/isatty：console 返回字符设备 mode，文件返回 size；P7 stdio 可选顺带行缓冲；验证：cat 正常，isatty(1)==true。

## 6. 文档

- [x] 6.1 撰写 `phase8.md`：差异表 + VFS/initramfs/exec-from-path 每代码块逐行中文讲解 + Windows/macOS 运行命令 + 真实 QEMU 输出。**硬指标验收（对照 AGENTS.md，全部满足才可勾选）**：① 用 `diff -rq phase7/ phase8/`（排除 kernel.bin 与构建产物）列出本 phase 新增/修改文件清单；② 统计 phase8.md 中讲解代码块数（` ```c `/` ```.S ` 围栏数）≥ 清单文件数；③ 清单中每个文件在 phase8.md 都有对应讲解代码块（逐一对照）；④ 每个讲解为中文逐行注释，解释"做什么/为什么"，非复述代码；⑤ `make && qemu` 实测输出与文档记录一致。
- [x] 6.2 更新 `KNOWLEDGE.md`（通用知识定位：写机制原理，不写 GeOS 实现细节——实现讲解归 phase8.md）：新增"文件系统"词条（文件描述符与 file 对象、VFS file_ops 抽象、cpio newc 归档格式、exec-by-path 语义、fstat/isatty 约定——原理层），标注 `file:line` 回查源码；登记进第 9 章阅读路线表；验证：词条为原理层通用知识，file:line 回查成立。
