## Why

`GeOS` is a learning project: an ARM64 bare-metal kernel that currently boots on QEMU `virt` and prints a string over the PL011 UART (built from the prior study chat). The goal is not to ship a product but to **learn operating systems by building one** — translating the OS theory already studied (Linux threads, fork/exec, page tables, syscalls, exception levels) into a working ARM64 kernel.

The problem: there is no structured plan connecting the current "prints a string" milestone to a *real* kernel (one that runs isolated user programs, preemptively scheduled, with syscalls and memory protection). Without that plan, each next step is a guess. This change proposes the full phase-by-phase roadmap and establishes a hard requirement carried through every artifact: **every phase must be taught with complete explanation, and every piece of code must ship with detailed, line-by-line commentary** — because the purpose is learning, not just producing binaries.

## What Changes

- Establish a phased build plan for `GeOS` from "prints a string" to a minimally complete OS kernel (Phases 0–7).
- Phase 0 — Foundations: fix the stack, add an ARM64 exception vector table (`VBAR_EL1`), proper PL011 status-polled output, and a `kprintf`.
- Phase 1 — Memory management: parse the QEMU device tree, build a physical page-frame allocator, turn on the MMU with ARM64 page tables, add a kernel heap.
- Phase 2 — Interrupts: GIC driver, EL1 physical timer, exception dispatch (sync vs IRQ).
- Phase 3 — Processes: `task_struct`/thread control block, per-thread kernel stacks, context switch, scheduler.
- Phase 4 — User mode + syscalls: drop to EL0, `svc`-based syscall ABI, `write`/`exit`/`getpid`.
- Phase 5 — Process model: ELF loader, `fork`, `exec`, `wait`/`exit`, orphan handling.
- Phase 6 — Devices & FS: framebuffer + font rendering, initramfs/simple FS, input.
- Phase 7 — Robustness: signals, copy-on-write fork, SMP scale-out.
- Every phase and every code block is documented with thorough explanation; this is a non-negotiable constraint, not an optional nicety.

## Capabilities

### New Capabilities
- `geos-kernel`: The `GeOS` ARM64 kernel — its required runtime behaviors across all phases: boot/early setup, memory management (physical + virtual via MMU), interrupt/exception handling, process/thread management and scheduling, user-mode isolation with a syscall ABI, and the process lifecycle (`fork`/`exec`/`wait`/`exit`). The capability is introduced incrementally; this change's spec.md enumerates the requirements phase by phase.

### Modified Capabilities
<!-- None — this is the first capability for this project. -->

## Impact

- **Code**: `boot.S`, `kernel.c`, `linker.ld` (existing) will be extended; new files expected per phase (e.g. `vectors.S`, `mm.c`, `irq.c`, `proc.c`, `syscall.c`, `elf.c`).
- **Toolchain**: relies on `aarch64-elf-gcc` and `qemu-system-aarch64` (already present). `alpine/alpine.iso` remains a QEMU test fixture, unrelated to `GeOS` itself.
- **Target platform**: QEMU `virt` machine (`-cpu cortex-a53 -nographic`), PL011 UART at `0x09000000`, RAM base `0x40000000`. Real M1 bare-metal boot (m1n1 + device tree) is out of scope for now.
- **Learning constraint**: all implementation must be accompanied by detailed explanatory prose; this is tracked as a requirement in `tasks.md` and `design.md`.
