## MODIFIED Requirements

### Requirement: Phase 11 — Synchronization and scheduling are multi-core safe
The kernel SHALL protect all cross-core shared state with spinlocks/atomics (replacing the single-core "disable interrupts" assumption), run the scheduler on per-core queues, and handle inter-core rescheduling via SGI, per the `geos-smp` capability semantics.

#### Scenario: Shared state safe across cores
- **WHEN** multiple cores concurrently modify shared kernel state (scheduler, allocator, output)
- **THEN** the state remains consistent (no races, no lost updates), as enforced by locks

#### Scenario: Scheduling spans cores
- **WHEN** several tasks are runnable
- **THEN** they are scheduled across multiple online cores, with per-core queues and SGI-driven rescheduling
