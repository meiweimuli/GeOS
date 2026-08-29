## MODIFIED Requirements

### Requirement: Phase 8 — exec and syscalls integrate the filesystem
The kernel SHALL extend its syscall surface with file I/O (`open`/`read`/`write`/`close`/`lseek`/`fstat`) and SHALL load `execve` targets by resolving their path through the VFS-backed initramfs, while preserving the existing process/syscall foundations from Phases 0–7.

#### Scenario: Program loaded from a path
- **WHEN** a process calls `execve("/bin/hello", argv, envp)`
- **THEN** the kernel resolves `/bin/hello` through the VFS, loads its ELF, and the new program runs with the passed arguments

#### Scenario: File I/O from user programs
- **WHEN** a user program uses the new file syscalls on initramfs entries
- **THEN** reads and writes behave per the VFS semantics defined in `geos-vfs`, with negative-errno returns on failure
