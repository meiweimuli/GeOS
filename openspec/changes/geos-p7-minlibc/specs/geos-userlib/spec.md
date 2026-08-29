## Purpose

The user-side minimal C library that turns GeOS user programs from raw inline-assembly syscall stubs into ordinary C sources calling `printf`, `malloc`, and `strlen`. It provides program startup, syscall wrappers with errno, formatted output, heap allocation, and string utilities, plus the build flow that compiles and embeds such programs into the kernel. It is the A2 decision of the "run real programs" north star: a self-written, fully explained minimal libc.

## ADDED Requirements

### Requirement: Library program startup (crt0)
The library SHALL provide a `crt0` startup sequence that reads `argc`/`argv` from the ABI-conformant initial stack, zeroes the program's BSS, calls `main(argc, argv)`, and exits with `main`'s return value.

#### Scenario: main returns to exit
- **WHEN** a user program's `main` returns normally
- **THEN** the process exits with `main`'s return code via the exit syscall

#### Scenario: BSS is zeroed before main
- **WHEN** a user program starts and reads an uninitialized global
- **THEN** the value is zero, because crt0 zeroed BSS before calling main

### Requirement: Syscall wrappers with errno
The library SHALL provide a generic `syscall(n, ...)` wrapper and typed wrappers for the implemented syscalls, mapping the kernel's negative-errno returns to the POSIX convention: set `errno = -ret` and return `-1`.

#### Scenario: Failed syscall sets errno
- **WHEN** a user program calls a wrapper and the kernel returns a negative errno
- **THEN** the wrapper sets the global `errno` to the absolute value and returns `-1`

### Requirement: Formatted output
The library SHALL provide `printf`/`snprintf`/`vsnprintf` supporting at least `%d`, `%u`, `%x`, `%p`, `%s`, `%c`, and `%%`, writing output to the console via the `write` syscall.

#### Scenario: Mixed-format printf
- **WHEN** a user program calls `printf("free=%d addr=%p\n", n, p)`
- **THEN** the decimal value of `n` and the hexadecimal value of `p` appear on the console

### Requirement: Heap allocation over brk
The library SHALL provide `malloc`/`free`/`calloc`/`realloc` backed by the `brk` syscall, reusing freed blocks and avoiding corruption.

#### Scenario: Allocate, free, reallocate
- **WHEN** a user program allocates blocks, frees them, and reallocates
- **THEN** the returned pointers are usable, non-overlapping while live, and freed memory is reused without corruption

### Requirement: String utilities
The library SHALL provide `strlen`, `strcmp`, `strncmp`, `strcpy`, `memcpy`, `memset`, and `memmove` with standard semantics.

#### Scenario: String operations work
- **WHEN** a user program uses the string utilities on its data
- **THEN** results match standard C string-library semantics

### Requirement: User programs build through the library
The user-side build flow SHALL compile user programs against the library (crt0 + libc), link them, and make them loadable by the kernel via the established embedding flow.

#### Scenario: hello program runs via libc
- **WHEN** a user program using only `printf`/`malloc`/`exit` is compiled, embedded, and executed on GeOS
- **THEN** it prints expected output and exits cleanly
