## MODIFIED Requirements

### Requirement: Phase 9 — Faults and signals integrate
The kernel SHALL route user-mode faults through the signal mechanism: a user fault with a termination default action terminates the process via the signal path (Phase 6 user-fault isolation), and a process with a handler installed for the faulting signal receives delivery instead of immediate termination.

#### Scenario: Handled fault runs handler
- **WHEN** a user process faults on a signal for which it installed a handler
- **THEN** the handler runs and, on `sigreturn`, the process resumes instead of being killed

#### Scenario: Unhandled fault terminates
- **WHEN** a user process faults on a signal with no handler installed
- **THEN** the process is terminated with that signal, and other tasks continue running
