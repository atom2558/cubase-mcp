// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Johann-Peter Hartmann
// Bridge between the MCP server thread and Cubase's IProjectPluginHost (main thread).
#pragma once

#include "projectplugin_iface.h"
#include <string>
#include <optional>

namespace CubaseMcp {

struct RequestResult
{
	bool ok = false;          // callback said "finished" (not "failed" / timeout)
	bool timedOut = false;
	std::string json;         // response document from Cubase
	std::string error;        // our own error text
};

/** Process-wide host access. The first plug-in instance that obtains IProjectPluginHost registers it. */
class HostBridge
{
public:
	static HostBridge& instance ();

	void setHost (Steinberg::IProjectPluginHost* host); // nullptr to clear
	bool hasHost () const;

	/** Run a JSON request on Cubase's main thread and wait for the callback. Thread-safe. */
	RequestResult request (const std::string& json, double timeoutSeconds);

private:
	HostBridge () = default;
	struct Impl;
	Impl* impl ();
};

void log (const char* fmt, ...);

} // namespace CubaseMcp
