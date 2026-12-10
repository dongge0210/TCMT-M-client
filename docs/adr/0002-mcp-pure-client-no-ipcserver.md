# ADR-0002: MCP Mode Is an IPC Client, Never an IPC Server

## Status

Accepted

## Context

TCMT exposes two distinct protocols:

- **MCP** uses JSON-RPC over standard input and standard output (stdio) to expose tools to its caller.
- **TCMT internal IPC** publishes a schema and hardware snapshot from the regular monitoring process to clients such as Avalonia.

MCP mode (`--mcp`) can run alongside the regular monitoring process or independently.

The regular monitoring process owns the shared-memory block and IPC endpoint. Starting another `IPCServer` in MCP mode would compete for the same endpoint and make ownership of the published snapshot ambiguous.

At the same time, MCP must remain usable when no regular monitoring process is running.

## Decision

MCP mode MUST NOT create shared memory or construct or start an `IPCServer`.

Instead, MCP mode starts only the stdio MCP server and makes one bounded `IPCClient` connection attempt during startup.

The startup behavior is as follows:

1. **IPC connection succeeds**
   - Tool handlers read the schema-described shared-memory snapshot.
   - MCP closes the IPC transport after setup.
   - The mapped shared-memory snapshot remains available for subsequent reads.

2. **IPC connection fails**
   - Tool handlers use their direct hardware-read paths where implemented.
   - MCP does not start a collector.
   - MCP does not create an IPC endpoint as a fallback.

The choice between these paths is made once during startup.

MCP does not automatically reconnect or switch data sources if the regular monitoring process starts or stops later.

The direct-read path is tool- and platform-specific. It is not required to expose the same fields or provide the same data coverage as the shared-memory path.

## Consequences

### Benefits

- The regular monitoring process remains the sole owner of the IPC endpoint and published snapshot.
- MCP cannot create a competing server or interfere with Avalonia clients.
- When a regular monitoring process is available, MCP can reuse its existing hardware snapshot instead of starting another collector.
- MCP remains usable without the regular monitoring process, provided the relevant tools implement direct hardware reads.
- MCP's stdio protocol remains independent of the internal hardware IPC transport.

### Constraints and Trade-offs

- Direct hardware-read coverage may be incomplete.
- Data returned by the direct-read path may differ from the shared-memory snapshot.
- The two paths are not guaranteed to expose identical fields, update intervals, or levels of data completeness.
- MCP does not automatically recover from a monitoring-process lifecycle change after startup.
- Tool availability and data coverage depend on the platform and the implementation of each tool.

## Implementation Notes

MCP tool availability and data coverage are platform-dependent.

The IPC-backed path reads the existing monitoring snapshot through the schema-described shared-memory interface.

The direct-read path depends on the hardware-reading implementation of each tool.

The two data sources are intentionally not required to provide identical fields, update intervals, or levels of completeness.

The existence of direct-read support for a tool does not imply that all MCP tools can operate independently of the regular monitoring process.
