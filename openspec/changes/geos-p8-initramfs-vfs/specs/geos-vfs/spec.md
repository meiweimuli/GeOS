## Purpose

The kernel filesystem capability: a minimal virtual file system (file objects, per-process fd table, `open`/`read`/`write`/`close`/`lseek`/`fstat`) layered over an initramfs in cpio newc format, enabling the kernel to load user programs and data from paths instead of hard-coded embedded arrays.

## ADDED Requirements

### Requirement: Virtual file system with fd table
The kernel SHALL provide a minimal VFS with file objects and a per-process file descriptor table, where descriptors `0`, `1`, `2` map to the console device.

#### Scenario: Console descriptors work
- **WHEN** a user program reads from descriptor 0 or writes to descriptors 1 or 2
- **THEN** it reads from / writes to the console

### Requirement: File syscalls
The kernel SHALL implement `open`, `read`, `write`, `close`, `lseek`, and `fstat` as syscalls operating on the fd table.

#### Scenario: Open and read a file
- **WHEN** a user program opens a path that exists in the initramfs, reads from the returned fd, then closes it
- **THEN** it receives the file's content and the fd is released

#### Scenario: Bad path returns error
- **WHEN** a user program opens a path that does not exist
- **THEN** the open syscall returns a negative errno (e.g. `-ENOENT`)

### Requirement: initramfs loading (cpio newc)
The kernel SHALL parse an embedded cpio archive in `newc` format at boot, building a lookup table from file paths to data and length.

#### Scenario: Archive entries enumerated
- **WHEN** the kernel finishes parsing the initramfs
- **THEN** every archived file path (e.g. `/bin/hello`, `/motd.txt`) is resolvable to its data

### Requirement: exec loads program by path
The kernel SHALL load a user program for `execve` by resolving its path through the VFS instead of only from embedded buffers.

#### Scenario: Executed program from filesystem
- **WHEN** a process calls execve with a path that exists in the initramfs
- **THEN** the ELF bytes at that path are handed to the ELF loader and the process runs the new image

### Requirement: fstat and isatty semantics
The kernel SHALL report file metadata via `fstat`: console descriptors report a character-device mode (so `isatty` is true and stdio uses line buffering), and regular files report their size.

#### Scenario: Console is a tty
- **WHEN** a user program calls `fstat` on descriptor 1
- **THEN** the reported mode indicates a character device

#### Scenario: Regular file size
- **WHEN** a user program calls `fstat` on a file fd
- **THEN** the reported size equals the archived file's length

### Requirement: Learning documentation
Every code change delivered under this phase SHALL be accompanied by a detailed phase-level explanation and line-by-line commentary for every code block, consistent with the project's learning-purpose constraint.

#### Scenario: Code ships with explanation
- **WHEN** any file is added or modified for Phase 8
- **THEN** the change is presented together with a written explanation of the underlying OS concept and a per-line description of what the code does
