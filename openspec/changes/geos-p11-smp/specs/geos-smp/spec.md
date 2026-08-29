## Purpose

The kernel multi-core capability: spinlocks and atomic operations for cross-core synchronization, waking secondary cores via the DTB spin-table, per-core data and run queues, SGI/IPI inter-core interrupt communication for rescheduling and wake-ups, and simple load balancing. It moves the kernel from single-core interrupt-disabling synchronization to real parallel execution.

## ADDED Requirements

### Requirement: Spinlock and atomic primitives
The kernel SHALL provide spinlocks and atomic increment based on exclusive load/store (`ldxr`/`stxr`), and SHALL protect all cross-core shared data structures (scheduler state, run queues, page allocator, heap, console output) with them.

#### Scenario: Contended shared counter
- **WHEN** multiple cores increment a shared counter concurrently under a spinlock
- **THEN** the final value equals the expected total (no lost updates)

### Requirement: Secondary core startup
The kernel SHALL wake the cores parked at boot via the DTB spin-table, giving each core its own kernel stack, vector table, and entry into the scheduler loop.

#### Scenario: All cores online
- **WHEN** the kernel completes SMP bring-up
- **THEN** every online core prints its `mpidr`/core id and participates in scheduling

### Requirement: Per-core run queues
The kernel SHALL maintain a per-core run queue and per-core `current`, so each core schedules tasks independently from its own queue.

#### Scenario: Cores run different tasks
- **WHEN** multiple tasks are runnable across cores
- **THEN** tasks are scheduled on more than one core concurrently

### Requirement: SGI/IPI for reschedule and wake
The kernel SHALL use GIC SGIs to (a) trigger a reschedule on another core and (b) wake a core that entered a low-power wait.

#### Scenario: Cross-core reschedule
- **WHEN** a core makes a task runnable that another core should run
- **THEN** an SGI causes the target core to re-run its scheduler

### Requirement: Simple load balancing
The kernel SHALL let a core with an empty run queue steal runnable tasks from another core's queue.

#### Scenario: Steal from busy core
- **WHEN** one core's run queue is empty and another's is non-empty
- **THEN** the idle core takes a runnable task from the busy core

### Requirement: Memory barrier usage
The kernel SHALL use the appropriate barriers (`dmb`/`isb`) around spinlock acquire/release and SGI/timer coordination so that lock ordering and visibility hold across cores.

#### Scenario: Lock ordering visible
- **WHEN** a core releases a spinlock after writing shared data
- **THEN** an acquiring core observes the writes (barrier semantics documented per site)

### Requirement: Learning documentation
Every code change delivered under this phase SHALL be accompanied by a detailed phase-level explanation and line-by-line commentary for every code block, consistent with the project's learning-purpose constraint.

#### Scenario: Code ships with explanation
- **WHEN** any file is added or modified for Phase 11
- **THEN** the change is presented together with a written explanation of the underlying OS concept and a per-line description of what the code does
