# ADR-0005: Unified IPCServer with Platform-Specific `#ifdef` Sections

## Status

Accepted

## Context

TCMT originally maintained two separate IPC server classes:

- `NamedPipeServer` for Windows.
- `IPCServer` for macOS Unix Domain Sockets and POSIX shared memory.

The classes exposed nearly identical APIs, including `Start`, `Stop`, `UpdateSchema`, and `SerializeSchema`.

Maintaining separate implementations duplicated protocol logic. Changes to schema handling, handshakes, message formats, and keep-alive behavior had to be maintained in multiple places.

A unified class was chosen to reduce duplicated protocol code while retaining platform-specific transport implementations.

## Decision

Merge the Windows `NamedPipeServer` implementation into `IPCServer`, using platform-specific preprocessor guards in a single implementation file, `IPCServer.cpp`.

The header, `IPCServer.h`, declares one `IPCServer` class with platform-conditional member variables:

- Windows: `HANDLE` and `PipeClientInfo`.
- POSIX-based implementation: `int listenFd_` and `ClientInfo`.

The implementation is divided into platform-specific sections:

- `#ifdef _WIN32`: Windows Named Pipe and shared-memory implementation.
- `#else`: Unix Domain Socket and POSIX shared-memory implementation.

Common protocol operations, including schema serialization, schema updates, and schema transmission, retain equivalent behavior across the platform-specific sections.

The old `NamedPipeServer` files may remain in the repository for compatibility or historical reasons, but the unified `IPCServer` is the intended server implementation.

## Consequences

### Benefits

- A single public `IPCServer` interface is maintained.
- Protocol constants and message types are shared through `IPCData.h`.
- Windows clients can use the same schema-driven protocol as macOS clients.
- Common protocol behavior is easier to compare and keep consistent.
- Platform-specific transport code remains isolated behind compile-time guards.

### Costs and Constraints

- The implementation still contains substantial platform-specific code in one source file.
- The two transport implementations must remain behaviorally consistent.
- Platform-specific resource lifecycles and error handling cannot be assumed to be identical.
- The Windows implementation uses Windows Named Pipes and Windows shared memory.
- The POSIX implementation manages its own shared memory using `shm_open` and `mmap`.
- `ClientType` supports different client categories, including Avalonia and MCP clients.

## Implementation Scope

The unified `IPCServer` design currently has application-level integration on Windows and macOS.

Platform-specific implementation status:

| Platform | Transport implementation | Application-level integration |
|---|---|---|
| Windows | Named Pipe and Windows Shared Memory | Integrated |
| macOS | Unix Domain Socket and POSIX Shared Memory | Integrated |
| Linux | POSIX-related IPC implementation exists in the source tree | Pending |

Linux must not be described as having complete IPC server support until its application startup path, server lifecycle, shared-memory publication, and client interoperability have been integrated and verified.

The unified class design does not imply that every platform has completed IPC server integration.
