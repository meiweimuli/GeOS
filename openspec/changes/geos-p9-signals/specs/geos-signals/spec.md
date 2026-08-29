## Purpose

The kernel signal capability: processes can be notified of asynchronous events (faults, kill from other processes, or user-requested signals), can install handlers that run in their own context, can mask signals, and receive default actions such as termination. It connects the exception path to the process model.

## ADDED Requirements

### Requirement: Signal state per process
The kernel SHALL track, per process, a set of pending signals, a signal mask, and a table of handlers for the supported signals (at least SIGSEGV, SIGILL, SIGFPE, SIGINT, SIGTERM, SIGKILL).

#### Scenario: Signal state initialized
- **WHEN** a process is created
- **THEN** its handler table holds default dispositions and its pending set is empty

### Requirement: kill syscall
The kernel SHALL provide a `kill(pid, sig)` syscall that marks the target process's pending set.

#### Scenario: Signal pending after kill
- **WHEN** one process calls `kill(pid, sig)` for an existing process
- **THEN** the target's pending set contains the signal

### Requirement: signal/sigaction syscall
The kernel SHALL provide a `signal(sig, handler)` syscall (simplified `sigaction`) that installs or clears a user handler, and SHALL reject attempts to set handlers for uncatchable signals (SIGKILL, SIGSTOP).

#### Scenario: Handler installed
- **WHEN** a user program installs a handler for a catchable signal
- **THEN** the process handler table holds the given address for that signal

### Requirement: Delivery on return to user mode
The kernel SHALL deliver pending, unmasked signals at the transition back to user mode (after a syscall returns or when a task is scheduled in).

#### Scenario: Handler runs in process context
- **WHEN** a pending unmasked signal is delivered
- **THEN** control enters the user handler in the process's own context, and on handler completion execution resumes at the interrupted point

### Requirement: sigreturn restores context
The kernel SHALL provide a `sigreturn` syscall that restores the pre-signal register context and resumes the interrupted instruction.

#### Scenario: Execution resumes after handler
- **WHEN** a handler calls `sigreturn`
- **THEN** the original register state (including pc, sp, pstate) is restored and execution continues where it was interrupted

### Requirement: Masking semantics
The kernel SHALL honor a per-process signal mask, SHALL not deliver masked signals, and SHALL automatically block the delivered signal while its handler runs.

#### Scenario: Masked signal deferred
- **WHEN** a process masks a signal and that signal is sent
- **THEN** the signal stays pending and is delivered after the mask is cleared

### Requirement: Default actions
The kernel SHALL implement default signal actions, at minimum: terminate the process for SIGSEGV/SIGILL/SIGFPE/SIGINT/SIGTERM, and ignore unmasked harmless signals where appropriate; SIGKILL and SIGSTOP SHALL always be effective and uncatchable.

#### Scenario: Fault terminates via signal
- **WHEN** a user process triggers a fault (e.g. null dereference) whose default action is termination
- **THEN** the process is terminated with the corresponding signal, reusing the user-fault isolation path from Phase 6

### Requirement: Learning documentation
Every code change delivered under this phase SHALL be accompanied by a detailed phase-level explanation and line-by-line commentary for every code block, consistent with the project's learning-purpose constraint.

#### Scenario: Code ships with explanation
- **WHEN** any file is added or modified for Phase 9
- **THEN** the change is presented together with a written explanation of the underlying OS concept and a per-line description of what the code does
