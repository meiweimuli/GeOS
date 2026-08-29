## MODIFIED Requirements

### Requirement: Phase 10 — fork and page faults use virtual memory
The kernel SHALL change `fork` from full page-copy to copy-on-write sharing, and SHALL upgrade the user page-fault path to service COW copies and demand-paged allocations before falling back to termination, per the `geos-vm` capability semantics.

#### Scenario: fork is lazy
- **WHEN** a process forks
- **THEN** the child shares read-only pages with the parent (no eager content copy), and first writes create private copies

#### Scenario: Resolvable user faults resume
- **WHEN** a user fault is resolvable (COW or demand paging)
- **THEN** the kernel services it and resumes the instruction; only unresolvable faults terminate the process
