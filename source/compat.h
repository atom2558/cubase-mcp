// Which Cubase build we run in and how its internals were found (docs/robustness.md).
// There is no list of allowed builds: every internal is located by its code (abi_resolver.h) on whatever
// build runs, and a feature fails only when something it needs cannot be found unambiguously.
#pragma once

#include "nlohmann/json.hpp"
#include <string>

namespace Compat {

struct Build
{
	bool inCubase = false; // false in the test host
	std::string version;   // CFBundleVersion, e.g. 16.0.5.174
	std::string uuid;      // LC_UUID of the Cubase executable (per architecture)
	std::string arch;      // arm64 / x86_64
};

const Build& build ();

/** A Cubase build on which a release of the extension passed the live suite (docs/compatibility.md). Informational:
 *  it turns "untested" into "verified" in the feature report and enables or disables nothing. */
struct Verified
{
	const char* version;   // Cubase CFBundleVersion
	const char* uuid;      // LC_UUID of its executable (arm64)
	const char* extension; // cubase-mcp version that was checked
	const char* date;
	const char* evidence;  // what was run
};

/** The entry for the running build, or null when this build has not been checked. */
const Verified* verifiedBuild ();

/** Build and the resolution state of every internal used so far (for cubase_status). */
nlohmann::json report ();

} // namespace Compat
