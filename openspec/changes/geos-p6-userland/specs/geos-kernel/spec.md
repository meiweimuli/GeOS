## MODIFIED Requirements

### Requirement: Phase 6 — User-mode fault isolation
The kernel SHALL distinguish user-mode (EL0) synchronous faults from kernel faults, and SHALL terminate only the faulting user process (freeing its resources and scheduling another task) instead of halting the entire kernel.

#### Scenario: User null-pointer dereference
- **WHEN** a user program executes an access that raises a Data Abort or Instruction Abort at EL0 (ESR EC `0x20`/`0x21`/`0x24`/`0x25`)
- **THEN** the kernel prints the faulting PID, PC, FAR, EC and terminates that process, then continues running other tasks

#### Scenario: Kernel fault still halts
- **WHEN** a synchronous fault occurs at EL1
- **THEN** the kernel prints a diagnostic and halts, preserving the pre-Phase-6 behavior for kernel faults

### Requirement: Phase 6 — ABI-conformant initial user stack
The kernel SHALL construct a user program's initial stack in accordance with AAPCS64 before entering its entry point: `argc` at the initial `sp`, followed by `argv[]` pointers and a NULL terminator, then `envp[]` pointers and a NULL terminator, with `sp` kept 16-byte aligned.

#### Scenario: Program reads its arguments
- **WHEN** a user program starts and reads `argc` from its initial stack pointer
- **THEN** `argc` equals the number of arguments the kernel passed, and each `argv[i]` points to a readable NUL-terminated string

### Requirement: Phase 6 — exec passes arguments and environment
The kernel SHALL provide an `execve`-style syscall that replaces the process image and passes user-supplied argument and environment strings into the new program via the initial stack.

#### Scenario: Executed program sees its argv
- **WHEN** a process calls the exec syscall with an argv and envp array
- **THEN** the new program's initial stack contains the passed `argc`/`argv`/`envp`, and the program runs from the new image's entry point

### Requirement: Phase 6 — Floating-point execution for user programs
The kernel SHALL enable floating-point/SIMD execution for EL0 and SHALL preserve each task's floating-point register state across context switches.

#### Scenario: User floating-point math
- **WHEN** a user program executes floating-point instructions and is preempted or switched
- **THEN** its floating-point computation completes correctly and its FP state is not corrupted by other tasks

### Requirement: Phase 6 — Heap growth via brk
The kernel SHALL provide a `brk` syscall that grows or shrinks the process data segment, mapping or unmapping pages as needed, and returning the new program break.

#### Scenario: malloc-style allocation
- **WHEN** a user program repeatedly calls `brk` to extend its heap
- **THEN** the new pages are mapped into the process address space and reusable by the program

### Requirement: Phase 6 — Safe copy of user pointers
The kernel SHALL copy data to/from user memory through bounds-checked copy routines, and SHALL return `-EFAULT` when a user pointer is unmapped or otherwise invalid instead of faulting the kernel.

#### Scenario: Invalid user buffer to write
- **WHEN** a user process calls `write` with a buffer pointer that does not map to a valid user address
- **THEN** the syscall returns `-EFAULT` and the kernel does not halt

### Requirement: Phase 6 — Syscall table dispatch
The kernel SHALL dispatch syscalls by looking up a syscall number in a table, and SHALL return `-ENOSYS` for numbers outside the table.

#### Scenario: Unknown syscall number
- **WHEN** a user process invokes a syscall number that is not implemented
- **THEN** the kernel returns `-ENOSYS` rather than crashing

### Requirement: Phase 6 — Negative errno convention
The kernel SHALL return negative errno values from syscalls (Linux convention), letting the user-side layer map them to `errno`.

#### Scenario: Failure surfaces as negative errno
- **WHEN** a syscall fails
- **THEN** the kernel returns a negative value whose absolute value is a documented errno (e.g. `-EFAULT`, `-ENOSYS`)

### Requirement: Phase 6 — Learning documentation
Every code change delivered under this phase SHALL be accompanied by a detailed phase-level explanation and line-by-line commentary for every code block, consistent with the project's learning-purpose constraint.

#### Scenario: Code ships with explanation
- **WHEN** any file is added or modified for Phase 6
- **THEN** the change is presented together with a written explanation of the underlying OS concept and a per-line description of what the code does
