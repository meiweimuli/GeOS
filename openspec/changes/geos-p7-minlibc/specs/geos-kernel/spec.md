## MODIFIED Requirements

### Requirement: Phase 7 — User programs run through the minimal libc
The kernel SHALL support user programs built against the self-written minimal C library (`geos-userlib`): the kernel's existing exec/argv/brk/write/exit interfaces must be sufficient for such programs to start with correct `argc`/`argv`, allocate memory via `brk`, print via `write`, and exit cleanly.

#### Scenario: Libc hello program runs
- **WHEN** a user program compiled against the minimal libc (using `printf`, `malloc`, `exit`) is loaded and exec'd
- **THEN** it prints its output and exits with its return code, without raw inline-assembly syscalls in user code

#### Scenario: Errno surfaces from kernel returns
- **WHEN** a syscall invoked through the libc wrapper fails
- **THEN** the kernel returns a negative errno and the wrapper sets `errno` accordingly
