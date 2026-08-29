## Why

Phase 7（geos-p7-minlibc）让用户程序以普通 C 编写，但程序仍以 `user_elf` C 数组嵌入内核，且没有文件概念——程序读不了数据、`exec` 的 path 还是占位。真正的"跑真程序"需要：程序与数据以"文件"存在，内核从文件系统取 ELF 字节。这一 phase 交付极简 VFS 与 initramfs：程序从 cpio 归档加载，系统调用扩展为 `open/read/write/close/lseek/fstat`，`execve(path)` 从路径解析程序——GeOS 第一次拥有"文件系统"这个内核子系统。

## What Changes

- 新增极简 VFS：`struct file{type,pos,ops}`、每进程 fd 表（fd0/1/2=console 设备）、`open/read/write/close/lseek/fstat` 系统调用。
- 新增 initramfs：cpio（newc）格式归档打包用户 ELF 与数据文件，嵌入内核；启动时解析构建 `name → data/len` 表。
- `execve(path, argv, envp)` 从 VFS 解析路径、取 ELF 字节交给现加载器；不再只认嵌入的单一程序。
- `fstat`/`isatty`：fd0/1/2 返回字符设备 mode（isatty→行缓冲），普通文件返回 size。
- init 程序：首个"应用"——列出文件系统条目并读取文件内容（ls/cat 雏形）。
- 构建流程：用户程序与数据 → cpio 归档 → 嵌入内核；改文件即换程序。

## Capabilities

### New Capabilities
- `geos-vfs`: 内核文件系统能力——极简虚拟文件系统（文件对象、fd 表、open/read/write/close/lseek/fstat）、initramfs（cpio newc）解析与查找、execve 从路径加载程序。这是内核独立于进程/内存/中断的又一子系统。

### Modified Capabilities
- `geos-kernel`: 在既有需求上新增 Phase 8（VFS/initramfs 集成）需求——exec 通过路径从 VFS 加载程序、系统调用面扩展为文件 I/O。delta spec 追加到 `openspec/specs/geos-kernel/spec.md`。

## Impact

- **代码**（基于 phase7）：
  - 新增 `vfs.h/c`（file/fd 表/open/read/write/close/lseek/fstat）、`initramfs.h/c`（cpio 解析）、`fs_init.c`（归档装载）。
  - `syscall.c`：`sys_call_table` 增加 open/read/write/close/lseek/fstat；`execve` 改走 VFS 路径解析。
  - `user/`：演示程序 hello/cat/ls/args + 数据文件（如 motd.txt）打包进 cpio。
  - `Makefile`：用户程序 → cpio → 嵌入内核（替代逐程序 user_elf 嵌入）。
- **约定**：文件描述符语义（0/1/2=console，3+ = 归档内文件）；VFS 层与设备层分离的接口（ops 表）。
- **约束延续**：所有新代码附逐行中文讲解文档（Phase 8 文档）。
