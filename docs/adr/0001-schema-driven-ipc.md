# ADR-0001: Schema-Driven IPC for Cross-Platform Shared Memory

## Status

Accepted

## Context

The initial IPC design used a fixed-layout `SharedMemoryBlock` structure, with both the C++ backend and C# frontend compiled against the same `DataStruct.h` definition.

Any field addition, removal, or reordering could require coordinated changes and rebuilds on both sides. A second structure, `IPCDataBlock`, was later introduced in `IPCData.h` with a different memory layout. Maintaining both structures created parallel data representations and increased the risk of inconsistent updates.

A schema-driven protocol was needed to decouple the frontend from the backend's in-memory structure layout.

## Decision

Adopt a schema-driven IPC protocol based on `IPCDataBlock`.

During the `HelloAck` handshake, the backend publishes a `SchemaHeader` followed by an array of `FieldDef` entries. Each `FieldDef` describes a field's name, offset, data type, and size.

The schema is transmitted over the platform-specific IPC transport:

- Windows: Named Pipe.
- macOS: Unix Domain Socket.
- Linux: POSIX-related IPC implementation exists in the source tree, but application-level integration remains pending.

The frontend parses the published schema and accesses shared-memory fields using the advertised offsets. Fields are resolved by name rather than relying on matching C++ and C# struct layouts.

The schema includes a version field (`uint8_t version`) so that protocol evolution can be managed explicitly. Compatibility must still be validated by the reader; the presence of a version field alone does not guarantee compatibility between arbitrary versions.

`IPCDataBlock` is the canonical shared-memory data structure. The legacy `SharedMemoryBlock` structure is retired and is not part of the intended IPC contract.

## Consequences

### Benefits

- The frontend no longer needs to mirror the backend's complete C++ structure layout.
- Fields can be added or changed without requiring the frontend to reproduce the backend's struct layout.
- Consumers can read only the fields they recognize.
- Field offsets and sizes are communicated through the schema rather than duplicated as fixed frontend assumptions.
- The same schema-driven data model can be used with different platform-specific IPC transports.

### Costs and Constraints

- The schema builder must accurately describe the actual `IPCDataBlock` layout.
- Field names, offsets, sizes, and data types must remain consistent with the data being published.
- The frontend must validate schema metadata before reading shared memory.
- Platform-specific fields must not be published on platforms where they are not populated.
- Schema field-count limits must be respected. Exceeding the consumer's supported capacity can result in fields being discarded.
- Platform-specific IPC transport implementations still require independent integration and verification.

## Implementation Notes

The schema-driven IPC design has application-level integration on Windows and macOS.

The current canonical data structure is defined in:

- `src/core/IPC/IPCData.h`

The Windows schema builder derives offsets from `IPCDataBlock`. The previous `SharedMemoryBlock` definition and its repository references were removed. A repository-wide check of `src` and `AvaloniaUI` on 2026-10-14 found no remaining references.

macOS also uses `IPCDataBlock`, but its schema builder has platform-specific field definitions and size declarations. These must remain consistent with the actual structure layout.

Linux retains parts of the POSIX IPC implementation, but application-level IPC server integration is not yet complete.

The existence of shared structures or platform-specific IPC source code must not be interpreted as proof of complete application-level integration or runtime verification on that platform.
