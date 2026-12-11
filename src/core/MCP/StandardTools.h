#pragma once

namespace tcmt {
namespace ipc {
class IPCClient;
}

namespace mcp {

class MCPServer;

// Registers the tool set every build exposes. The IPC schema and the JSON
// shape of each tool are defined once here; only the direct-read fallback is
// compiled per platform. Adding a tool in one place therefore adds it to the
// macOS, Linux and Windows builds together.
void RegisterStandardTools(MCPServer& server, ipc::IPCClient& ipc, bool useIpc);

// Process-wide setup for the readers used when no collector is running
// (Windows: COM, WMI and the temperature bridge). Harmless when the IPC path
// is in use, since it only prepares the fallback.
bool InitializeStandardReaders();
void ShutdownStandardReaders();

}  // namespace mcp
}  // namespace tcmt
