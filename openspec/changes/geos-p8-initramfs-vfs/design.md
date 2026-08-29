## Context

GeOS Phase 7（geos-p7-minlibc）让用户程序用自写 libc 编译，但程序仍以 `user_elf` C 数组嵌入，内核无文件概念，`sys_execve` 的 path 是占位（P6 遗留，design D4 明确 path 语义延后到本 phase）。本 change 交付内核第一个文件子系统：极简 VFS + initramfs（cpio newc），exec 从路径加载程序。

相关既有物：
- P6 `sys_execve(path, argv, envp)` 接口已立，但 path 未接 VFS（`proc.c` 只认嵌入数组）。
- P6 `sys_call_table`：write/exit/getpid/fork/execve/wait/brk 已入表，负 errno 约定。
- P7 `user/` 构建体系 + `user_elf.h/c` 嵌入流程（本 phase 扩展为 cpio 打包）。
- P7 `mini_stdio` 无缓冲直写（`fstat→isatty` 后 P7 stdio 可在 P8 后续加行缓冲，但本 phase 核心是内核侧 VFS）。
- 现有文件结构：`uart.c`（console 设备）、`elf.c`（加载器）、`mm.c`（页分配）。

## Goals / Non-Goals

**Goals:**
- 每进程 fd 表 + file 对象；open/read/write/close/lseek/fstat 六系统调用。
- initramfs（cpio newc）解析 → path→data 查找表；exec 从 VFS 取 ELF。
- console 作为设备（fd0/1/2）；fstat/isatty 语义正确。
- 构建流程：用户程序+数据 → cpio → 嵌入内核。

**Non-Goals:**
- 不做目录层级/权限/挂载/缓存/块设备（virtio-blk 不在本 phase）。
- 不做动态文件写入回写（initramfs 只读）。
- 不做 P7 stdio 的行缓冲改造（可顺带，非必须）。
- 不做设备驱动模型（pl011 仍直接 MMIO，device model 属 P12 可选）。

## Decisions

### D1: VFS 用 ops 表 + 单文件类型
`struct file { int type; long pos; const struct file_ops *ops; void *data; }`，`file_ops = {read, write, lseek, fstat}`。console 与归档文件各自实现 ops；VFS 层统一走 ops。
- **替代**：开关类型判断。弃：ops 表是 VFS 的教学核心（"同构接口屏蔽不同后端"），也是 P12 设备模型的雏形。

### D2: initramfs 只读、启动时展开为数组
`initramfs_init` 解析 cpio → 内存里维护 `struct fs_entry { const char *name; const char *data; unsigned len; }` 数组（编译期最大条目数）。查找线性扫描。
- **替代**：保留 cpio 原始区按需查找。弃：展开为扁平数组更简单，教学清晰；文件数量小（演示级），线性扫描足够。

### D3: exec 路径解析在 VFS 层
`sys_execve` 把 path 经 `copy_from_user` 取入内核 → `vfs_open(path)` 查 initramfs → 取得 ELF 字节地址/长度 → 交给 `elf_load`。`elf_load` 改为接收"字节源"而非只认全局数组。
- **替代**：exec 仍只认嵌入数组，VFS 仅服务文件读取。弃：那违背本 phase 目标；exec-from-path 是"真程序"的必经点。

### D4: fd 表固定小数组、每进程一份
`struct task_struct` 增加 `struct file *fd[MAX_FD]`（如 16），fork 时按"共享还是复制"决策（本项目选复制 fd 表，引用同一 file 对象）；exec 保留 fd（Unix 语义）。
- **替代**：全局 fd 表。弃：进程隔离要求每进程 fd 表；fork 语义是教学点。

### D5: cpio 构建流程接入 Makefile
新增 `mkinitramfs` 步骤（Python/脚本）：把 `user/*.elf` 与数据文件打成 cpio newc → `initramfs.h/c`（C 数组）嵌入内核。替代逐个 `user_elf.h/c` 嵌入。
- **替代**：手写固定数组。弃：改文件即换程序是"文件系统"体验的关键。

### D6: lseek 与 fstat 先最小实现
`lseek(fd, off, whence)` 支持 SEEK_SET/CUR/END（pos 推进）；`fstat` 填最小 `struct stat { st_mode, st_size }`（mode 字符设备=console / 常规文件）。P7 stdio 可选顺带用 isatty 实现行缓冲。
- **替代**：lseek/fstat 直接返回 ENOSYS。弃：ls/cat 演示需要 fstat（size），行缓冲需要 isatty。

## Risks / Trade-offs

- **[cpio 解析细节（newc 头部/对齐/魔数）]** → 逐字节讲解；用真实 `cpio` 命令生成归档验证。
- **[fd 复制 vs 共享的语义]** → 选复制 fd 表（每个进程独立视图），文档说明与 Linux `CLONE_FILES` 的区别。
- **[exec 从 VFS 取字节后，原 user_elf 全局数组是否保留]** → 保留作回退/首个 initramfs 加载前的引导程序；文档说明。
- **[initramfs 只读，写文件返回错误]** → open 带 O_WRONLY 返回 -EROFS；文档明示。

## Migration Plan

在 phase7 目录基础上拷贝为 phase8。先建 VFS + initramfs 与文件 syscall，再接 exec-from-path；最后替换构建流程为 cpio。保持每步可 `make && qemu`。

## Open Questions

- 无（fd 复制、exec 回退、只读语义均已在决策中定案）。
