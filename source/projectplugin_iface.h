// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Johann-Peter Hartmann
// Cubase 16 "Project Plugin" interfaces, reconstructed by reverse engineering Cubase 16.0.5.174.
// Not an official Steinberg API. Names follow Cubase RTTI; method names are our own.
#pragma once

#include "pluginterfaces/base/funknown.h"

namespace Steinberg {

//------------------------------------------------------------------------
/** Implemented by us; Cubase calls it after a request ran (on its main thread).
    VTable order from the lambda in ProjectPluginHost::request (Cubase 0x10189f468). */
class IProjectPluginRequestCallback : public FUnknown
{
public:
	/** [3] request accepted and about to run */
	virtual void PLUGIN_API requestStarted (uint64 requestId) = 0;
	/** [4] request finished; json = response document (response_name, response_status, ...) */
	virtual void PLUGIN_API requestFinished (uint64 requestId, const char* const& json) = 0;
	/** [5] request failed (service missing or returned an error) */
	virtual void PLUGIN_API requestFailed (uint64 requestId) = 0;
};

//------------------------------------------------------------------------
/** Implemented by Cubase (Steinberg::ProjectPluginHost, a global singleton). */
class IProjectPluginHost : public FUnknown
{
public:
	/** [3] queue a JSON request for projectplugin.bundle (IProjectPluginService). */
	virtual tresult PLUGIN_API request (const char* const& json, IProjectPluginRequestCallback* callback,
	                                    uint64& requestId) = 0;
	/** [4] looks a request up by id (semantics not yet known; not used). */
	virtual tresult PLUGIN_API lookupRequest (uint64 requestId) = 0;

	static const FUID iid;
};
DECLARE_CLASS_IID (IProjectPluginHost, 0x575879F1, 0xB27048BF, 0x821DBE11, 0x9CD3835F)

//------------------------------------------------------------------------
/** Implemented by project plugins (Cubase's own AXtFlowPlugin implements it as a stub). */
class IProjectPlugin : public FUnknown
{
public:
	/** [3] semantics unknown; Cubase's own implementation is an empty void function. */
	virtual void PLUGIN_API projectPluginReserved0 () = 0;

	static const FUID iid;
};
DECLARE_CLASS_IID (IProjectPlugin, 0x7352BE70, 0xC2C64F31, 0x96D15C58, 0x8BBBBAE7)

/** Second project plugin interface; [3] returns a flag Cubase stores per plug-in (AXtFlowPlugin returns 1). */
class IProjectPlugin2 : public FUnknown
{
public:
	virtual int32 PLUGIN_API projectPluginFlag () = 0;

	static const FUID iid;
};
DECLARE_CLASS_IID (IProjectPlugin2, 0x1BCAC41C, 0x0F0346AE, 0xA4A929B2, 0xAA9B925A)

} // namespace Steinberg
