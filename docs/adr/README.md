# Architecture Decision Records

This directory contains the architectural decisions made during
the development of TCMT-M.

ADRs document significant architectural choices, their context,
and their consequences.

## Decision Records

| ADR | Title | Status |
|---|---|---|
| [ADR-0001](0001-schema-driven-ipc.md) | Schema-driven IPC for cross-platform shared memory | Accepted |
| [ADR-0002](0002-mcp-pure-client-no-ipcserver.md) | MCP mode is an IPC client, never an IPC server | Accepted |
| [ADR-0005](0005-unified-ipcserver-with-ifdef.md) | Unified IPCServer with platform #ifdef | Accepted |

## Status Definitions

- **Proposed** — Under consideration.
- **Accepted** — The architectural decision has been accepted.
- **Superseded** — Replaced by a newer architectural decision.
- **Deprecated** — No longer applicable.

## Guidelines

- Each ADR should describe one significant architectural decision.
- Accepted decisions should preserve their historical context.
- Implementation progress should not be confused with decision status.
- When an accepted architectural decision changes, create a new ADR
  and link it to the previous decision.
- Minor clarifications and factual corrections may be documented
  without changing the original architectural decision.
