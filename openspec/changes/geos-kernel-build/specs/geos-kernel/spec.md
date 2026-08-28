## Purpose

`GeOS` is an ARM64 bare-metal kernel built on QEMU `virt` as a hands-on operating-systems learning project; this capability specifies the required runtime behaviors the kernel must grow phase by phase, from a string-printing stub to a minimally complete OS that runs isolated, scheduled user programs through syscalls.

## ADDED Requirements

### Requirement: Phase 0 — Safe kernel stack
The kernel SHALL run with a dedicated stack region reserved in RAM (not descending into device MMIO), so that function calls, locals, and later per-thread kernel stacks have valid memory.

#### Scenario: Stack resides in RAM
- **WHEN** the kernel initializes
- **THEN** the stack pointer is set to the top of a reserved `.bss` region inside the RAM area starting at `0x40000000`, and grows toward lower addresses within that reserved region

### Requirement: Phase 0 — Exception vector table
The kernel SHALL install an ARM64 exception vector table at `VBAR_EL1` covering all 16 entries (sync/IRQ/FIQ/SError × EL1-SP0/EL1-SP1/EL0-AArch64/EL0-AArch32) and SHALL report faults (e.g. invalid access, undefined instruction) instead of silently hanging.

#### Scenario: Kernel fault is reported
- **WHEN** the kernel executes an instruction that raises a synchronous exception at EL1
- **THEN** control transfers to the installed vector, and the kernel prints a diagnostic identifying the exception before halting

### Requirement: Phase 0 — Robust UART output
The kernel SHALL transmit characters over the PL011 UART by polling the Flag Register (`FR`, offset `0x18`) and waiting until the transmit FIFO is not full before writing the Data Register (`DR`, offset `0`).

#### Scenario: No character lost under backpressure
- **WHEN** the kernel writes a sequence of characters
- **THEN** each character is written only after `FR[5]` (TXFF) is clear, so no write is dropped

### Requirement: Phase 0 — Kernel formatted output
The kernel SHALL provide a `kprintf` routine supporting at least `%d`/`%u` (decimal), `%x`/`%p` (hexadecimal), `%s` (string), and `%c` (character), backed by the UART driver.

#### Scenario: Formatted diagnostic
- **WHEN** the kernel calls `kprintf("free=%d addr=%p\n", n, p)`
- **THEN** the decimal value of `n` and the hexadecimal value of `p` are printed over UART

### Requirement: Phase 0 — Learning documentation
Every code change delivered under this capability SHALL be accompanied by a detailed phase-level explanation and line-by-line commentary for every code block, because the project's purpose is learning, not only producing a binary.

#### Scenario: Code ships with explanation
- **WHEN** any file is added or modified for a phase
- **THEN** the change is presented together with a written explanation of the underlying OS concept and a per-line description of what the code does

### Requirement: Phase 1 — Device tree parsing
The kernel SHALL parse the device tree blob (DTB) provided by the boot environment to discover the RAM physical extent and essential device addresses, rather than hard-coding memory layout.

#### Scenario: RAM size discovered at runtime
- **WHEN** the kernel receives the DTB pointer at entry
- **THEN** it extracts the memory node's base and size and uses them to bound the physical allocator

### Requirement: Phase 1 — Physical page-frame allocator
The kernel SHALL provide a physical page-frame allocator that allocates and frees 4 KiB page frames, tracking free/used state, for use by the page-table and heap subsystems.

#### Scenario: Allocate then free a page
- **WHEN** the kernel requests one free 4 KiB page frame
- **THEN** it receives a unique physical address, and after freeing it the frame becomes available again

### Requirement: Phase 1 — MMU enabled with page tables
The kernel SHALL enable the MMU using ARM64 page tables (mapped via `TTBR1_EL1`), establishing a virtual address space where the kernel runs at virtual addresses and all memory accesses after enablement use virtual addresses.

#### Scenario: Virtual addressing active
- **WHEN** the kernel completes MMU bring-up
- **THEN** subsequent code executes using virtual addresses and a documented linear/identity mapping for kernel memory

### Requirement: Phase 1 — Kernel heap
The kernel SHALL provide a dynamic kernel heap (e.g. `kmalloc`/`kfree`) built on top of the page-frame allocator for arbitrary-size allocations.

#### Scenario: Dynamic allocation
- **WHEN** the kernel requests a 128-byte buffer from the heap
- **THEN** it receives a virtual-address pointer usable until explicitly freed

### Requirement: Phase 2 — Interrupt controller
The kernel SHALL drive the GIC (Generic Interrupt Controller) present on QEMU `virt` and enable IRQ routing so device and timer interrupts can be delivered.

#### Scenario: Interrupts enabled
- **WHEN** the kernel finishes IRQ setup
- **THEN** the GIC is programmed to deliver at least the EL1 timer interrupt to the CPU

### Requirement: Phase 2 — Timer interrupt
The kernel SHALL configure the EL1 physical timer to raise periodic interrupts.

#### Scenario: Periodic tick
- **WHEN** the timer is programmed with a period
- **THEN** a timer IRQ is delivered to the kernel at approximately that period

### Requirement: Phase 2 — Exception dispatch
The kernel SHALL distinguish synchronous exceptions (svc, faults) from asynchronous IRQs and dispatch each to the appropriate handler.

#### Scenario: IRQ vs syscall separation
- **WHEN** an IRQ and a `svc` are taken
- **THEN** the IRQ handler and the synchronous-handler path are invoked independently

### Requirement: Phase 3 — Thread control block
The kernel SHALL represent each execution flow with a thread control block (task_struct-equivalent) holding register state, stack pointer, and scheduling state.

#### Scenario: Thread is schedulable
- **WHEN** a new thread is created
- **THEN** a control block is allocated describing its saved context and stack

### Requirement: Phase 3 — Context switch
The kernel SHALL be able to switch execution from one thread to another by saving the current register state and restoring the target's, including switching the kernel stack pointer (`sp_el0`) and, when applicable, the address space (`TTBR0_EL1`).

#### Scenario: Switch between two threads
- **WHEN** the scheduler selects a different runnable thread
- **THEN** the CPU resumes executing the target thread with its own register set and stack

### Requirement: Phase 3 — Preemptive scheduler
The kernel SHALL preemptively schedule runnable threads, using the timer interrupt as the scheduling heartbeat.

#### Scenario: Preemption occurs
- **WHEN** a running thread's time slice expires
- **THEN** the scheduler switches to another runnable thread without the running thread cooperating

### Requirement: Phase 4 — User mode execution
The kernel SHALL be able to enter unprivileged execution (EL0) to run isolated user code in its own address space.

#### Scenario: User code runs isolated
- **WHEN** the kernel launches a user program and returns to EL0
- **THEN** the program executes with user privileges and cannot directly access kernel memory

### Requirement: Phase 4 — Syscall ABI
The kernel SHALL expose a syscall interface entered via the `svc` instruction, with arguments in registers `x0`–`x7`, the syscall number in `x8`, and the return value in `x0`.

#### Scenario: Syscall invoked from EL0
- **WHEN** a user program executes `svc #0` with a valid syscall number in `x8`
- **THEN** the kernel handler runs, performs the call, and returns a result in `x0` to EL0

### Requirement: Phase 4 — Core syscalls
The kernel SHALL implement at least `write` (to UART), `exit`, and `getpid` syscalls.

#### Scenario: write syscall
- **WHEN** a user program issues `write` with a buffer and length
- **THEN** the bytes are emitted over UART and the count is returned

### Requirement: Phase 5 — ELF loader
The kernel SHALL load an ELF-format user program: parse headers, map loadable segments into the user address space, and set up the initial user stack/arguments.

#### Scenario: Load and start an ELF
- **WHEN** the kernel is given a valid ELF image
- **THEN** its segments are mapped and execution begins at the ELF entry point in EL0

### Requirement: Phase 5 — fork
The kernel SHALL provide `fork`, creating a child process that duplicates the parent's address space and execution context.

#### Scenario: Child is a copy
- **WHEN** a process calls `fork`
- **THEN** the child starts as a copy of the parent and returns a distinct PID

### Requirement: Phase 5 — exec
The kernel SHALL provide `exec`, replacing the current process's address space with a newly loaded program image.

#### Scenario: Address space replaced
- **WHEN** a process calls `exec` on an ELF
- **THEN** the old program is discarded and the new program runs from its entry point

### Requirement: Phase 5 — wait, exit, and orphan handling
The kernel SHALL provide `wait`/`exit` so processes can be reaped, and SHALL adopt orphaned children (the PID-1-equivalent reaps them).

#### Scenario: Orphan adopted
- **WHEN** a parent process exits while its children are still running
- **THEN** the children are adopted by the init process and remain reaped correctly

### Requirement: Phase 6 — Framebuffer text rendering
The kernel SHALL be able to render text to the framebuffer by drawing glyphs pixel-by-pixel (no VGA text mode on ARM).

#### Scenario: Text on screen
- **WHEN** the kernel draws a string to the framebuffer
- **THEN** the corresponding glyphs appear as pixels

### Requirement: Phase 6 — Program loading from storage
The kernel SHALL load user programs from an initial filesystem/initramfs rather than only from hard-coded buffers.

#### Scenario: Load program from FS
- **WHEN** the kernel looks up a program path in the initramfs
- **THEN** it obtains the ELF bytes to hand to the ELF loader

### Requirement: Phase 7 — Signals
The kernel SHALL support basic signals: default actions, and user-registered signal handlers with signal masks.

#### Scenario: Signal delivered
- **WHEN** a signal is sent to a process with a handler installed
- **THEN** the handler runs in the process context

### Requirement: Phase 7 — Copy-on-write fork
The kernel SHALL optimize `fork` using copy-on-write so parent and child share page frames until one writes.

#### Scenario: COW copy on write
- **WHEN** parent or child writes to a shared forked page
- **THEN** a private copy is made for the writer without affecting the other

### Requirement: Phase 7 — SMP scale-out
The kernel SHALL wake the additional CPU cores parked at boot and run the scheduler across all online cores.

#### Scenario: Second core runs threads
- **WHEN** secondary cores are started
- **THEN** runnable threads are scheduled on more than one physical core
