// Minimal MCP server (Streamable HTTP transport, JSON responses) running inside Cubase.
#pragma once

namespace CubaseFlow {

constexpr int kDefaultPort = 7720; // override with env CUBASE_MCP_PORT

/** Start/stop are reference counted: the first plug-in instance starts the server. */
void mcpServerAcquire ();
void mcpServerRelease ();

} // namespace CubaseFlow
