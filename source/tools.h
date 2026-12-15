// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Johann-Peter Hartmann
// MCP tools of cubase-mcp: definitions (name, schema, annotations) and handlers.
#pragma once

#include "nlohmann/json.hpp"
#include <atomic>
#include <functional>
#include <string>

namespace CubaseMcp::Tools {

/** Tool definitions for tools/list. Debug tools are only listed when debug mode is on. */
nlohmann::json list ();

struct Result
{
	bool known = true;          // false: no such tool (JSON-RPC error -32602)
	bool isError = false;       // tool ran but failed (result with isError: true)
	nlohmann::json structured;  // structuredContent (object) on success
	std::string text;           // text content
};

/** What the transport offers a running tool call: progress reports and a cancel flag. */
struct CallContext
{
	/** progress (increasing), total (0 = unknown), message; may be called from another thread. Empty: not wanted. */
	std::function<void (double, double, const std::string&)> progress;
	std::atomic<bool> cancelled {false};
};

/** ctx may be null. A cancelled call returns isError with "cancelled" (renders stop as soon as Cubase allows). */
Result call (const std::string& name, const nlohmann::json& args, CallContext* ctx = nullptr);

/** Names the client of the calls on this thread (for change sets and the activity history). */
void setClient (const std::string& name);

/** Server instructions returned by initialize. */
const char* instructions ();

/** Debug tools (debug_inspect, raw_request) are enabled by env CUBASE_MCP_DEBUG=1 or the file
    ~/Library/Application Support/cubase-mcp/debug. */
bool debugEnabled ();

} // namespace CubaseMcp::Tools
