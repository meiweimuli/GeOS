## Purpose

The kernel virtual-memory capability: physical page metadata with reference counting, copy-on-write fork (share read-only pages, duplicate on first write), and demand paging (map lazily, allocate on first access). It upgrades the page-fault path from "terminate the process" to "service the fault and resume".

## ADDED Requirements

### Requirement: Physical page metadata and refcount
The kernel SHALL track each physical page's reference count, incrementing it when a page is shared or mapped and decrementing it when unmapped or freed, so a page is only returned to the allocator when its count reaches zero.

#### Scenario: Shared page not freed early
- **WHEN** a page is shared by more than one mapping and one of them is unmapped
- **THEN** the page remains valid for the other mappings and is only freed when the last reference drops

### Requirement: Copy-on-write fork
The kernel SHALL implement `fork` by sharing page frames read-only between parent and child, marking them with a COW indicator, and creating a private writable copy only when either side writes.

#### Scenario: Fork returns without copying contents
- **WHEN** a process forks
- **THEN** parent and child initially share the same read-only page frames, and each can write without corrupting the other

### Requirement: Write-fault COW service
The kernel SHALL service a write fault on a COW-marked page by allocating a fresh page, copying the content, and remapping it writable for the faulting process, then resuming the faulting instruction.

#### Scenario: Write triggers private copy
- **WHEN** parent or child writes to a shared COW page
- **THEN** a private writable copy is created for the writer and the other side's mapping is unaffected

### Requirement: Demand paging
The kernel SHALL map ELF program regions without allocating physical pages up front, and SHALL allocate and fill a page on first access via the page-fault path.

#### Scenario: Lazy page allocation
- **WHEN** a program touches a mapped-but-unallocated page for the first time
- **THEN** the kernel allocates and maps the page, and the instruction resumes correctly

### Requirement: Fault path services before terminating
The kernel SHALL, on a user fault, first attempt to resolve it (COW copy, demand-paging allocation); only if unresolvable SHALL it fall through to signal/termination (Phase 6/9 behavior).

#### Scenario: Resolvable fault resumes
- **WHEN** a user fault can be resolved by COW or demand paging
- **THEN** the faulting instruction is retried and execution continues

#### Scenario: Unresolvable fault terminates
- **WHEN** a user fault cannot be resolved
- **THEN** the process is terminated via the signal path and other tasks continue

### Requirement: Learning documentation
Every code change delivered under this phase SHALL be accompanied by a detailed phase-level explanation and line-by-line commentary for every code block, consistent with the project's learning-purpose constraint.

#### Scenario: Code ships with explanation
- **WHEN** any file is added or modified for Phase 10
- **THEN** the change is presented together with a written explanation of the underlying OS concept and a per-line description of what the code does
