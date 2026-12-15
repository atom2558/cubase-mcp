// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Johann-Peter Hartmann
// Watches Cubase for what clients did not do themselves and records it in the event journal (events.h):
// - edits in the project's undo history: Cubase's update handler (IUpdateHandler, the VST3 Base dependency
//   mechanism Cubase hands out through IHostClasses) notifies a dependent on the active project's root on every
//   such edit, made in Cubase or by a tool. A change that arrives while no tool changes anything is the user's;
//   a digest per track tells which tracks, markers or the tempo changed.
// - the active project (opened, closed, switched): compared once a second; Cubase sends no notification for it.
// - the selection: read twice a second while somebody listens (a stream, a wait, a recent poll); Cubase sends
//   no notification for it either.
// All Cubase access runs through ProjectApi (on Cubase's main thread); update() itself only sets a flag.
#include "watch.h"
#include "events.h"
#include "host_bridge.h"
#include "introspect.h"
#include "project_api.h"
#include "tools.h"

#include "pluginterfaces/base/funknown.h"

#include <CoreFoundation/CoreFoundation.h>

#include <atomic>
#include <chrono>
#include <map>
#include <set>
#include <mutex>
#include <thread>

using json = nlohmann::json;
using namespace Steinberg;

namespace CubaseMcp::Watch {

namespace P = ProjectApi;

static const TUID kUpdateHandlerIID = INLINE_UID (0xF5246D56, 0x86544D60, 0xB026AFB5, 0x7B697B37);
static const TUID kDependentIID = INLINE_UID (0xF52B7AAE, 0xDE72416D, 0x8AF18ACE, 0x9DD7BD5E);
static const TUID kHostClassesIID = INLINE_UID (0xEEC89683, 0x80DB4336, 0x9177273E, 0x138A763B);

struct IHostClassesRaw : FUnknown
{
	virtual tresult PLUGIN_API createInstance (const TUID cid, FUnknown** obj) = 0;
};
struct IUpdateHandlerRaw : FUnknown
{
	virtual tresult PLUGIN_API addDependent (FUnknown* object, FUnknown* dependent) = 0;
	virtual tresult PLUGIN_API removeDependent (FUnknown* object, FUnknown* dependent) = 0;
};

static std::atomic<bool> gDirty {false};
static std::atomic<long long> gLastUpdateMs {0};

static long long steadyMs ()
{
	return std::chrono::duration_cast<std::chrono::milliseconds> (std::chrono::steady_clock::now ().time_since_epoch ()).count ();
}

/** IDependent: lives as long as the process (Cubase keeps no reference count on dependents) */
struct Dependent : FUnknown
{
	virtual void PLUGIN_API update (FUnknown*, int32 message)
	{
		if (message == 1) // kChanged
		{
			gLastUpdateMs = steadyMs ();
			gDirty = true;
		}
	}
	tresult PLUGIN_API queryInterface (const TUID iid, void** obj) override
	{
		if (FUnknownPrivate::iidEqual (iid, kDependentIID) || FUnknownPrivate::iidEqual (iid, FUnknown::iid))
		{
			*obj = this;
			return kResultOk;
		}
		*obj = nullptr;
		return kNoInterface;
	}
	uint32 PLUGIN_API addRef () override { return 1; }
	uint32 PLUGIN_API release () override { return 1; }
};
static Dependent gDependent;

//------------------------------------------------------------------------
static std::mutex gStateMutex;      // the watcher's state below
static std::string gProjectId, gProjectName;
static int gProjectTracks = 0;
static FUnknown* gWatched = nullptr; // project root we are a dependent of (live project only)
static json gBaseline;               // digest of the project as the clients left it
static bool gClientChanged = false;  // a tool changed the project since the baseline
static std::string gSelection;       // selection digest last reported
static std::string gSelectionPending;
static int gSelectionStable = 0;
static bool gSelectionKnown = false;

static std::atomic<bool> gRunning {false};
static std::atomic<bool> gLoopDone {true};
static std::thread gThread;

/** addDependent / removeDependent through Cubase's update handler (main thread) */
static bool dependency (FUnknown* object, bool on)
{
	bool ok = false;
	std::string err;
	Introspect::runGuarded (
	    [&] {
		    auto ctx = Introspect::lookup ("context");
		    IHostClassesRaw* hc = nullptr;
		    if (!ctx || ctx->queryInterface (kHostClassesIID, (void**)&hc) != kResultOk || !hc)
			    return;
		    FUnknown* uh = nullptr;
		    tresult cr = hc->createInstance (kUpdateHandlerIID, &uh);
		    hc->release ();
		    IUpdateHandlerRaw* u = nullptr;
		    if (cr == kResultOk && uh && uh->queryInterface (kUpdateHandlerIID, (void**)&u) == kResultOk && u)
		    {
			    ok = (on ? u->addDependent (object, &gDependent) : u->removeDependent (object, &gDependent)) == kResultOk;
			    u->release ();
		    }
		    if (uh)
			    uh->release ();
	    },
	    err);
	return ok;
}

static json projectRef () { return {{"id", gProjectId}, {"name", gProjectName}, {"tracks", gProjectTracks}}; }

static std::string label (const std::string& name) { return name.empty () ? "the project" : "\"" + name + "\""; }

/** Compare the project with the baseline; an edit nobody's tool made is the user's. Caller holds gStateMutex. */
static void checkContent (bool clientsChange)
{
	json now;
	try
	{
		now = Tools::digestNow ();
	}
	catch (const std::exception&)
	{
		return; // no project (the project check handles that)
	}
	if (clientsChange || gBaseline.is_null () || now.value ("project", "") != gBaseline.value ("project", ""))
	{
		gBaseline = now;
		return;
	}
	std::map<std::string, json> before, after;
	for (auto& t : gBaseline["tracks"])
		before[t["id"]] = t;
	for (auto& t : now["tracks"])
		after[t["id"]] = t;
	json tracks = json::array ();
	std::vector<std::string> ids, names;
	for (auto& [id, t] : after)
	{
		auto b = before.find (id);
		json c = {{"id", id}, {"name", t["name"]}};
		if (b == before.end ())
			c["change"] = "added";
		else if (b->second["name"] != t["name"])
			c["change"] = "renamed", c["was"] = b->second["name"];
		else if (b->second["h"] != t["h"])
			c["change"] = "changed";
		else
			continue;
		tracks.push_back (c);
		ids.push_back (id);
		names.push_back (t["name"]);
		if (b != before.end () && b->second["name"] != t["name"])
			names.push_back (b->second["name"]);
	}
	for (auto& [id, t] : before)
		if (!after.count (id))
		{
			tracks.push_back ({{"id", id}, {"name", t["name"]}, {"change", "removed"}});
			ids.push_back (id);
			names.push_back (t["name"]);
		}
	bool markers = now["markers"] != gBaseline["markers"], tempo = now["tempo"] != gBaseline["tempo"];
	gBaseline = now;
	if (tracks.empty () && !markers && !tempo)
		return; // nothing cubase-mcp reads (automation, controllers, mixer): no event
	std::string summary = "The user edited " + label (now.value ("name", "")) + " in Cubase:";
	std::string sep = " ";
	for (auto& t : tracks)
	{
		std::string c = t["change"], n = t["name"];
		summary += sep + (c == "changed" ? n : c == "renamed" ? "renamed " + t.value ("was", "") + " to " + n : c + " track " + n);
		sep = ", ";
	}
	if (markers)
		summary += sep + "markers", sep = ", ";
	if (tempo)
		summary += sep + "tempo or time signature";
	json ev = {{"by", "user"}, {"project", {{"id", now["project"]}, {"name", now["name"]}}}, {"tracks", tracks}, {"markers_changed", markers}, {"tempo_changed", tempo}};
	json conflicts = Tools::mayConflict (ids, names, now.value ("project", ""));
	if (!conflicts.empty ())
	{
		ev["may_conflict_with"] = conflicts;
		summary += " (touches change set " + conflicts[0].get<std::string> () + (conflicts.size () > 1 ? " and others" : "") + ")";
	}
	ev["summary"] = summary;
	Events::emit ("project.edited", ev, "user");
}

/** The active project: opened, closed, switched. Caller holds gStateMutex. */
static void checkProject ()
{
	std::string id;
	FUnknown* ident = P::projectIdentity (&id);
	if (id == gProjectId)
		return;
	if (!gProjectId.empty ())
		Events::emit ("project.closed", {{"project", projectRef ()}, {"summary", label (gProjectName) + " was closed"}}, "user");
	// The old project is gone: Cubase sends dependents no kDestroyed, and removing the dependency would need the
	// dead object. The entry stays with the update handler and never fires again (the dependent is static).
	gWatched = nullptr;
	gProjectId = id;
	gBaseline = nullptr;
	gSelectionKnown = false;
	if (!ident)
	{
		gProjectName.clear ();
		gProjectTracks = 0;
		return;
	}
	json brief = P::projectBrief ();
	gProjectName = brief.value ("name", "");
	gProjectTracks = brief.value ("tracks", 0);
	if (dependency (ident, true))
		gWatched = ident;
	else
		log ("watch: cannot register for change notifications of %s", id.c_str ());
	checkContent (true);
	Events::emit ("project.opened", {{"project", projectRef ()}, {"summary", label (gProjectName) + " is now the open project"}}, "user");
}

/** The selection, while somebody listens; reported once it stayed the same for two reads. Caller holds gStateMutex. */
static void checkSelection ()
{
	if (gProjectId.empty () || !Events::interested ())
	{
		gSelectionKnown = false;
		return;
	}
	json sel;
	try
	{
		sel = Tools::selectionNow (2000);
	}
	catch (const std::exception&)
	{
		return;
	}
	if (sel.contains ("error"))
		return;
	std::string key;
	for (auto& p : sel.value ("parts", json::array ()))
		key += p.value ("id", "") + ",";
	key += "|";
	for (auto& n : sel.value ("notes", json::array ()))
		key += n.value ("id", "") + ",";
	if (!gSelectionKnown)
	{ // first read after somebody started listening: that is the state, not a change
		gSelection = gSelectionPending = key;
		gSelectionKnown = true;
		return;
	}
	if (key == gSelection)
	{
		gSelectionPending = key;
		return;
	}
	if (key != gSelectionPending)
	{
		gSelectionPending = key;
		gSelectionStable = 0;
		return;
	}
	if (++gSelectionStable < 1)
		return;
	gSelection = key;
	json parts = json::array ();
	for (auto& p : sel.value ("parts", json::array ()))
		if (parts.size () < 20)
			parts.push_back (p);
	int notes = sel.value ("note_count", 0);
	bool empty = sel.value ("empty", parts.empty () && notes == 0);
	std::string summary;
	if (empty)
		summary = "The user cleared the selection";
	else
	{
		summary = "The user selected ";
		if (!parts.empty ())
			summary += std::to_string (sel.value ("parts", json::array ()).size ()) + " part(s)";
		if (notes > 0)
			summary += (parts.empty () ? "" : " and ") + std::to_string (notes) + " note(s)";
		std::set<std::string> tracks;
		for (auto& p : sel.value ("parts", json::array ()))
			tracks.insert (p.value ("track_name", ""));
		for (auto& n : sel.value ("notes", json::array ()))
			tracks.insert (n.value ("track_name", ""));
		tracks.erase ("");
		if (!tracks.empty ())
		{
			summary += " on ";
			int i = 0;
			for (auto& t : tracks)
				summary += (i++ ? ", " : "") + t;
		}
		summary += " (get_selection has the ids)";
	}
	Events::emit ("selection.changed", {{"empty", empty}, {"parts", parts}, {"note_count", notes}, {"summary", summary}}, "user");
}

static void loop ()
{
	struct Done
	{
		~Done () { gLoopDone = true; }
	} done;
	long long lastProject = 0, lastSelection = 0;
	while (gRunning)
	{
		std::this_thread::sleep_for (std::chrono::milliseconds (250));
		if (Tools::paused ())
			continue;
		long long now = steadyMs ();
		std::unique_lock<std::mutex> change (Tools::changeMutex (), std::try_to_lock);
		if (!change.owns_lock ())
			continue; // a tool is changing the project: its own changes are not the user's
		std::lock_guard<std::mutex> l (gStateMutex);
		if (!gRunning)
			break; // stop() runs on the main thread: no more calls that need it
		if (now - lastProject >= 1000)
		{
			lastProject = now;
			checkProject ();
		}
		if (gClientChanged)
		{ // the tool's change and the notifications Cubase sends for it afterwards
			gClientChanged = false;
			gDirty = false;
			checkContent (true);
		}
		else if (gDirty && now - gLastUpdateMs >= 400 && !gProjectId.empty ())
		{
			gDirty = false;
			checkContent (false);
		}
		if (now - lastSelection >= 500)
		{
			lastSelection = now;
			checkSelection ();
		}
	}
}

void start ()
{
	if (gRunning.exchange (true))
		return;
	Events::setHooks (
	    [] { // a tool is about to change the project (it holds the change lock): a pending edit is the user's
		    std::lock_guard<std::mutex> l (gStateMutex);
		    if (gClientChanged)
		    { // the previous tool's change, not yet taken as the new baseline
			    gClientChanged = false;
			    gDirty = false;
			    checkContent (true);
		    }
		    else if (gDirty && !gProjectId.empty ())
		    {
			    gDirty = false;
			    checkContent (false);
		    }
	    },
	    [] {
		    std::lock_guard<std::mutex> l (gStateMutex);
		    gClientChanged = true;
	    });
	gLoopDone = false;
	gThread = std::thread (loop);
	log ("watch: started");
}

void stop ()
{
	if (!gRunning.exchange (false))
		return;
	// stop() runs on Cubase's main thread (terminate); the watcher may be waiting for that thread right now (every
	// Cubase read runs there), so keep its queue running until the watcher has left its loop
	for (int i = 0; i < 500 && !gLoopDone; ++i)
		CFRunLoopRunInMode (kCFRunLoopDefaultMode, 0.01, true);
	if (gThread.joinable ())
	{
		if (gLoopDone)
			gThread.join ();
		else
		{
			log ("watch: the watcher did not stop within 5 s; left running");
			gThread.detach ();
		}
	}
	Events::setHooks (nullptr, nullptr);
	std::lock_guard<std::mutex> l (gStateMutex);
	if (gWatched)
		dependency (gWatched, false); // the project is still open: take the dependent away before the code goes
	gWatched = nullptr;
	log ("watch: stopped");
}

} // namespace CubaseMcp::Watch
