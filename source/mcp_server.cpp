#include "mcp_server.h"
#include "host_bridge.h"
#include "introspect.h"
#include "project_api.h"
#include "version.h"

#include "nlohmann/json.hpp"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#include <atomic>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <sstream>
#include <thread>

using json = nlohmann::json;

namespace CubaseFlow {

static const char* kPayloadVersion = "2026.10.01"; // format ^\d{4}\.\d{2}\.\d{2}$ (projectplugin.bundle)

//------------------------------------------------------------------------
// Tools
//------------------------------------------------------------------------
struct ToolResult
{
	json content;
	bool isError = false;
};

static ToolResult textResult (const std::string& text, bool isError = false)
{
	return {json::array ({{{"type", "text"}, {"text", text}}}), isError};
}

static ToolResult runCubase (json payload, double timeout = 30.0)
{
	if (!payload.contains ("payload_version"))
		payload["payload_version"] = kPayloadVersion;
	auto r = HostBridge::instance ().request (payload.dump (), timeout);
	json out;
	out["request"] = payload;
	out["ok"] = r.ok;
	if (!r.error.empty ())
		out["error"] = r.error;
	if (!r.json.empty ())
	{
		auto parsed = json::parse (r.json, nullptr, false);
		out["response"] = parsed.is_discarded () ? json (r.json) : parsed;
	}
	return textResult (out.dump (2), !r.ok);
}

static json schemaObject (json props, json required = json::array ())
{
	return {{"type", "object"}, {"properties", std::move (props)}, {"required", std::move (required)}};
}

//------------------------------------------------------------------------
// Audio file length (seconds) from WAV/RF64/AIFF headers; < 0 if unknown.
static uint32_t le32 (const unsigned char* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }
static uint16_t le16 (const unsigned char* p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static uint32_t be32 (const unsigned char* p) { return ((uint32_t)p[0] << 24) | (p[1] << 16) | (p[2] << 8) | p[3]; }

static double audioFileSeconds (const std::string& path)
{
	FILE* f = fopen (path.c_str (), "rb");
	if (!f)
		return -1;
	unsigned char hdr[12];
	double result = -1;
	if (fread (hdr, 1, 12, f) == 12)
	{
		bool riff = !memcmp (hdr, "RIFF", 4) || !memcmp (hdr, "RF64", 4);
		bool aiff = !memcmp (hdr, "FORM", 4) && (!memcmp (hdr + 8, "AIFF", 4) || !memcmp (hdr + 8, "AIFC", 4));
		uint64_t ds64Data = 0;
		uint32_t byteRate = 0;
		unsigned char ch[8];
		while (result < 0 && fread (ch, 1, 8, f) == 8)
		{
			uint32_t size = riff ? le32 (ch + 4) : be32 (ch + 4);
			long next = ftell (f) + (long)size + (size & 1);
			if (riff && !memcmp (ch, "ds64", 4))
			{
				unsigned char b[16];
				if (fread (b, 1, 16, f) == 16)
					ds64Data = (uint64_t)le32 (b + 8) | ((uint64_t)le32 (b + 12) << 32);
			}
			else if (riff && !memcmp (ch, "fmt ", 4))
			{
				unsigned char b[16];
				if (fread (b, 1, 16, f) == 16)
					byteRate = le32 (b + 8);
			}
			else if (riff && !memcmp (ch, "data", 4) && byteRate)
			{
				uint64_t dataSize = (size == 0xFFFFFFFF && ds64Data) ? ds64Data : size;
				result = (double)dataSize / byteRate;
			}
			else if (aiff && !memcmp (ch, "COMM", 4))
			{
				unsigned char b[18];
				if (fread (b, 1, 18, f) == 18)
				{
					uint32_t frames = be32 (b + 2);
					// 80-bit IEEE extended sample rate
					int exp = ((b[8] & 0x7F) << 8) | b[9];
					uint64_t mant = 0;
					for (int i = 0; i < 8; ++i)
						mant = (mant << 8) | b[10 + i];
					double rate = ldexp ((double)mant, exp - 16383 - 63);
					if (rate > 0)
						result = frames / rate;
				}
			}
			if (fseek (f, next, SEEK_SET) != 0)
				break;
		}
	}
	fclose (f);
	return result;
}

static json rangeSchema ()
{
	return {{"type", "object"},
	        {"description", "Time range. mode 'Locators' uses the left/right locators; mode 'Seconds' uses start_time "
	                        "and duration (seconds)."},
	        {"properties",
	         {{"mode", {{"type", "string"}, {"enum", {"Locators", "Seconds"}}}},
	          {"start_time", {{"type", "number"}}},
	          {"duration", {{"type", "number"}}}}},
	        {"required", {"mode"}}};
}

static json toolList ()
{
	json clip = schemaObject ({
	    {"file_path", {{"type", "string"}, {"description", "Absolute path of a WAV/AIFF file"}}},
	    {"start_time", {{"type", "number"}, {"description", "Project position in seconds (default 0)"}}},
	    {"length", {{"type", "number"}, {"description", "Length in seconds (default: length of the file)"}}},
	    {"name", {{"type", "string"}, {"description", "Event name"}}},
	}, {"file_path"});
	json track = schemaObject (
	    {
	        {"type", {{"type", "string"}, {"enum", {"Audio", "MIDI", "folder", "folderGroup"}}}},
	        {"name", {{"type", "string"}}},
	        {"color", {{"type", "string"}, {"description", "#RRGGBBAA"}}},
	        {"select", {{"type", "boolean"}}},
	        {"clips", {{"type", "array"}, {"items", clip}, {"description", "Audio files to place on the new (Audio) track"}}},
	    },
	    {"type"});

	json pos = {{"type", {"number", "string"}},
	            {"description", "Project position: bar number (1 = project start, 9.5 = middle of bar 9), \"bar.beat.sixteenth.tick\" "
	                            "like \"5.3.1.0\", or seconds as \"12.5s\""}};
	json trackSel = {{"type", {"string", "integer"}}, {"description", "track id from project_overview, 1-based index, or exact name"}};

	return json::array ({
	    {{"name", "project_overview"},
	     {"description", "Overview of the open Cubase project: tempo map, time signatures and every track (id, index, name, "
	                     "type, folder) with its parts (id, start/end as bar.beat.sixteenth.tick, note count). Start here; "
	                     "the ids are used by the other editing tools."},
	     {"inputSchema", schemaObject (json::object ())}},
	    {{"name", "get_notes"},
	     {"description", "Read the MIDI notes of a track, optionally only those starting in a range. Each note has an id, "
	                     "pitch (number + name, C3 = 60), pos (bar.beat.sixteenth.tick), start (beats from 'from', or from "
	                     "the project start), length (beats, 1 = quarter note), velocity and channel."},
	     {"inputSchema", schemaObject ({{"track", trackSel}, {"from", pos}, {"to", pos}}, {"track"})}},
	    {{"name", "write_notes"},
	     {"description", "Write MIDI notes onto a MIDI/instrument track as ONE undo step. Note start = beats after 'start' "
	                     "(0, 0.5, 1.25 ...) or an absolute 'pos'; length in beats; pitch as number or name (C3 = 60). The "
	                     "notes go into the part under 'start' (or the part ending right there, which is extended); otherwise a part spanning whole bars is created. "
	                     "mode 'replace' first removes the notes that start inside [start, start+length) -- use it to "
	                     "rewrite a section (e.g. a bar) in place."},
	     {"inputSchema",
	      schemaObject ({{"track", trackSel},
	                     {"start", pos},
	                     {"length", {{"type", "number"}, {"description", "range length in beats (default: up to the last note end)"}}},
	                     {"mode", {{"type", "string"}, {"enum", {"add", "replace"}}, {"description", "default add"}}},
	                     {"notes",
	                      {{"type", "array"},
	                       {"items",
	                        schemaObject ({{"pitch", {{"type", {"integer", "string"}}, {"description", "60 or \"C3\", \"F#2\", \"Bb4\""}}},
	                                       {"start", {{"type", "number"}, {"description", "beats after the range start"}}},
	                                       {"pos", pos},
	                                       {"length", {{"type", "number"}, {"description", "beats (default 1)"}}},
	                                       {"velocity", {{"type", "integer"}, {"description", "1..127 (default 100)"}}},
	                                       {"channel", {{"type", "integer"}, {"description", "1..16 (default 1)"}}}},
	                                      {"pitch"})}}}},
	                    {"track", "start", "notes"})}},
	    {{"name", "edit_notes"},
	     {"description", "Change or delete existing notes (ids from get_notes) as ONE undo step. Per change: pitch or "
	                     "transpose (semitones), velocity, move (beats, +/-) or pos (absolute), length (beats). Notes whose "
	                     "pitch or timing change get new ids (returned in replaced_ids)."},
	     {"inputSchema",
	      schemaObject ({{"changes",
	                      {{"type", "array"},
	                       {"items",
	                        schemaObject ({{"id", {{"type", "string"}}},
	                                       {"pitch", {{"type", {"integer", "string"}}}},
	                                       {"transpose", {{"type", "integer"}}},
	                                       {"velocity", {{"type", "integer"}}},
	                                       {"move", {{"type", "number"}}},
	                                       {"pos", pos},
	                                       {"length", {{"type", "number"}}}},
	                                      {"id"})}}},
	                     {"delete", {{"type", "array"}, {"items", {{"type", "string"}}}, {"description", "note ids to delete"}}}})}},
	    {{"name", "add_track"},
	     {"description", "Add an empty track (one undo step). type midi (default), instrument, audio, folder or group."},
	     {"inputSchema", schemaObject ({{"type", {{"type", "string"}, {"enum", {"midi", "instrument", "audio", "folder", "group"}}}},
	                                    {"name", {{"type", "string"}}}})}},
	    {{"name", "update_track"},
	     {"description", "Rename a track, or delete it with all its parts (delete: true). One undo step."},
	     {"inputSchema", schemaObject ({{"track", trackSel}, {"name", {{"type", "string"}}}, {"delete", {{"type", "boolean"}}}}, {"track"})}},
	    {{"name", "edit_time"},
	     {"description", "Arrange whole sections across all tracks (one undo step): insert = insert empty time in [from, to) "
	                     "and push everything after it back; delete = cut [from, to) out and close the gap; clear = remove "
	                     "the content of [from, to) and leave the gap."},
	     {"inputSchema", schemaObject ({{"action", {{"type", "string"}, {"enum", {"insert", "delete", "clear"}}}}, {"from", pos}, {"to", pos}},
	                                   {"action", "from", "to"})}},
	    {{"name", "undo"},
	     {"description", "Undo (or redo with redo: true) the last edit steps in Cubase, e.g. to go back after listening."},
	     {"inputSchema", schemaObject ({{"steps", {{"type", "integer"}, {"description", "default 1"}}}, {"redo", {{"type", "boolean"}}}})}},
	    {{"name", "cubase_status"},
	     {"description", "Check that the Cubase MCP extension is connected to Cubase's project plug-in host."},
	     {"inputSchema", schemaObject (json::object ())}},
	    {{"name", "create_tracks"},
	     {"description", "Create tracks in the open Cubase project without any dialog. Audio tracks can be filled with "
	                     "audio files placed at positions given in seconds."},
	     {"inputSchema", schemaObject ({{"tracks", {{"type", "array"}, {"items", track}}}}, {"tracks"})}},
	    {{"name", "export_mix"},
	     {"description", "Render the project mix of a time range to an audio file (to listen to it). Returns the file "
	                     "path Cubase wrote (the MixDown folder; audiopreview.wav, numbered -01, -02 ... when it exists)."},
	     {"inputSchema",
	      schemaObject ({{"range", rangeSchema ()},
	                     {"file_type", {{"type", "string"}, {"enum", {"WAV", "AIFF"}}, {"description", "default WAV"}}}},
	                    {"range"})}},
	    {{"name", "transport"},
	     {"description", "Transport: Start (play), Stop, Record, Cycle. state switches the function on (true) or off (false)."},
	     {"inputSchema",
	      schemaObject ({{"action", {{"type", "string"}, {"enum", {"Start", "Stop", "Record", "Cycle"}}}},
	                     {"state", {{"type", "boolean"}, {"description", "default true"}}}},
	                    {"action"})}},
	    {{"name", "locators"},
	     {"description", "Get the left/right locators, or set them when both values (seconds) are given. Returns the "
	                     "locators after the change."},
	     {"inputSchema", schemaObject ({{"left_locator_time", {{"type", "number"}}},
	                                    {"right_locator_time", {{"type", "number"}}}})}},
	    {{"name", "get_musical_track"},
	     {"description", "Read tempo, key signature, chord or bar signature events in a time range."},
	     {"inputSchema",
	      schemaObject (
	          {{"type", {{"type", "string"}, {"enum", {"Tempo", "Key Signature", "Chord", "Bar Signature"}}}},
	           {"range", rangeSchema ()}},
	          {"type"})}},
	    {{"name", "raw_request"},
	     {"description", "Send a raw JSON request to Cubase's project plug-in service (command: CreateTracks | ExportMix | "
	                     "Transport | Locators | GetMusicalTrack). payload_version is added automatically."},
	     {"inputSchema", schemaObject ({{"payload", {{"type", "object"}}}, {"timeout_s", {{"type", "number"}}}},
	                                   {"payload"})}},
	    {{"name", "debug_inspect"},
	     {"description", "Reverse-engineering aid: inspect live host objects. action describe(handle) | qi(handle, iids[]) | "
	                     "vtable(handle, first, count) | call(handle, slot, args[], ret) | call(function, handle|'none', args[], ret) | adopt(address) | read(address, size). "
	                     "Roots: context, host, plugin, handler. call args: numbers, '#N', 'str:..', 'str16:..', 'buf:N', 'f:1.0'; "
	                     "ret: u64|i32|double|obj|void. Calls are guarded against crashes but can still corrupt state."},
	     {"inputSchema", schemaObject ({{"action", {{"type", "string"}, {"enum", {"describe", "qi", "vtable", "call", "adopt", "read"}}}},
	                                    {"handle", {{"type", "string"}}},
	                                    {"iids", {{"type", "array"}, {"items", {{"type", "string"}}}}},
	                                    {"first", {{"type", "integer"}}},
	                                    {"count", {{"type", "integer"}}},
	                                    {"slot", {{"type", "integer"}}},
	                                    {"args", {{"type", "array"}}},
	                                    {"ret", {{"type", "string"}}},
	                                    {"address", {{"type", "string"}}},
	                                    {"size", {{"type", "integer"}}},
	                                    {"function", {{"type", "string"}, {"description", "static (unslid) code address in the Cubase executable; this = handle (or 'none')"}}},
	                                    {"force", {{"type", "boolean"}, {"description", "allow release/destructor slots"}}}},
	                                   {"action"})}},
	    {{"name", "run_command"},
	     {"description", "Execute a Cubase command (any entry of the Key Commands dialog) on the open project, e.g. "
	                     "{category:'Edit', name:'Split At Cursor'}, {category:'Edit', name:'Undo'}, {category:'Transport', name:'Start'}. "
	                     "Commands act on the current selection / cursor like the menu item. Use list_commands to find names. "
	                     "check_only: report whether the command is currently enabled without running it."},
	     {"inputSchema", schemaObject ({{"category", {{"type", "string"}}},
	                                    {"name", {{"type", "string"}}},
	                                    {"check_only", {{"type", "boolean"}}}},
	                                   {"category", "name"})}},
	    {{"name", "list_commands"},
	     {"description", "Search Cubase's command catalogue (Key Commands: category + name, English internal names) for run_command."},
	     {"inputSchema", schemaObject ({{"filter", {{"type", "string"}, {"description", "case-insensitive substring, e.g. 'split', 'quantize'"}}},
	                                    {"limit", {{"type", "integer"}}}},
	                                   json::array ())}},
	});
}

static json musicalTrack (const char* type)
{
	json payload = {{"command", "GetMusicalTrack"},
	                {"type", type},
	                {"range", {{"mode", "Seconds"}, {"start_time", 0.0}, {"duration", 360000.0}}},
	                {"payload_version", kPayloadVersion}};
	auto r = HostBridge::instance ().request (payload.dump (), 10.0);
	json out = json::object ();
	if (r.ok && !r.json.empty ())
	{
		auto parsed = json::parse (r.json, nullptr, false);
		if (!parsed.is_discarded ())
			out["response"] = parsed;
	}
	return out;
}

static CubaseFlow::ProjectApi::TimeMap timeMap ()
{
	return CubaseFlow::ProjectApi::TimeMap::fromCubase (musicalTrack ("Tempo"), musicalTrack ("Bar Signature"));
}

static ToolResult jsonResult (const json& out) { return textResult (out.dump (1), out.is_object () && out.contains ("error")); }

static ToolResult callTool (const std::string& name, const json& args)
{
	namespace P = CubaseFlow::ProjectApi;
	try
	{
		if (name == "project_overview") return jsonResult (P::overview (timeMap ()));
		if (name == "get_notes") return jsonResult (P::getNotes (args, timeMap ()));
		if (name == "write_notes") return jsonResult (P::writeNotes (args, timeMap ()));
		if (name == "edit_notes") return jsonResult (P::editNotes (args, timeMap ()));
		if (name == "add_track") return jsonResult (P::addTrack (args));
		if (name == "update_track") return jsonResult (P::updateTrack (args));
		if (name == "edit_time") return jsonResult (P::editTime (args, timeMap ()));
	}
	catch (const std::exception& e)
	{
		return textResult (std::string ("error: ") + e.what (), true);
	}
	if (name == "undo")
	{
		int steps = std::clamp (args.value ("steps", 1), 1, 50);
		bool redo = args.value ("redo", false);
		json done = json::array ();
		for (int i = 0; i < steps; ++i)
		{
			auto r = CubaseFlow::Introspect::command ("Edit", redo ? "Redo" : "Undo", false);
			if (!r.value ("executed", false))
				break;
			done.push_back (i + 1);
		}
		json out = {{redo ? "redone" : "undone", (int)done.size ()}};
		return textResult (out.dump (), done.empty ());
	}
	if (name == "cubase_status")
	{
		json s = {{"plugin_version", CUBASE_FLOW_VERSION_STR}, {"host_available", HostBridge::instance ().hasHost ()}};
		return textResult (s.dump (2), !s["host_available"].get<bool> ());
	}
	if (name == "create_tracks")
	{
		json tracks = args.value ("tracks", json::array ());
		for (auto& t : tracks)
		{
			if (!t.contains ("clips"))
				continue;
			for (auto& c : t["clips"])
			{
				if (!c.contains ("type"))
					c["type"] = "Audio"; // required by Cubase
				if (!c.contains ("start_time"))
					c["start_time"] = 0.0;
				if (!c.contains ("length") && c.contains ("file_path"))
				{
					double len = audioFileSeconds (c["file_path"].get<std::string> ());
					if (len > 0)
						c["length"] = len; // Cubase creates a zero-length event without it
				}
			}
		}
		return runCubase ({{"command", "CreateTracks"}, {"tracks", tracks}});
	}
	if (name == "export_mix")
		return runCubase ({{"command", "ExportMix"},
		                   {"file_type", args.value ("file_type", "WAV")},
		                   {"range", args.value ("range", json {{"mode", "Locators"}})}},
		                  600.0);
	if (name == "transport")
		return runCubase ({{"command", "Transport"}, {"action", args.value ("action", "Stop")}, {"state", args.value ("state", true)}});
	if (name == "locators")
	{
		if (args.contains ("left_locator_time") && args.contains ("right_locator_time"))
		{
			auto set = runCubase ({{"command", "Locators"},
			                       {"action", "Set"},
			                       {"left_locator_time", args["left_locator_time"]},
			                       {"right_locator_time", args["right_locator_time"]}});
			if (set.isError)
				return set;
		}
		return runCubase ({{"command", "Locators"}, {"action", "Get"}});
	}
	if (name == "get_musical_track")
		return runCubase ({{"command", "GetMusicalTrack"},
		                   {"type", args.value ("type", "Tempo")},
		                   {"range", args.value ("range", json {{"mode", "Seconds"}, {"start_time", 0.0}, {"duration", 36000.0}})}});
	if (name == "debug_inspect")
	{
		namespace I = CubaseFlow::Introspect;
		std::string a = args.value ("action", "describe");
		std::string h = args.value ("handle", "context");
		json out;
		if (a == "describe") out = I::describe (h);
		else if (a == "qi") out = I::queryInterfaces (h, args.value ("iids", json::array ()));
		else if (a == "vtable") out = I::vtable (h, args.value ("first", 0), args.value ("count", 16));
		else if (a == "call") out = I::call (h, args.value ("slot", 0), args.value ("args", json::array ()), args.value ("ret", "u64"), args.value ("function", ""), args.value ("force", false));
		else if (a == "adopt") out = I::adopt (args.value ("address", ""));
		else if (a == "read") out = I::readMemory (args.value ("address", ""), args.value ("size", 64));
		else return textResult ("unknown action", true);
		bool err = out.is_object () && out.contains ("error");
		return textResult (out.dump (1), err);
	}
	if (name == "run_command" || name == "list_commands")
	{
		namespace I = CubaseFlow::Introspect;
		json out = name == "run_command"
		               ? I::command (args.value ("category", ""), args.value ("name", ""), args.value ("check_only", false))
		               : I::listCommands (args.value ("filter", ""), args.value ("limit", 200));
		bool err = out.contains ("error") || (out.contains ("executed") && !out["executed"].get<bool> ());
		return textResult (out.dump (1), err);
	}
	if (name == "raw_request")
		return runCubase (args.value ("payload", json::object ()), args.value ("timeout_s", 60.0));
	return textResult ("unknown tool: " + name, true);
}

//------------------------------------------------------------------------
// JSON-RPC
//------------------------------------------------------------------------
static json rpcError (const json& id, int code, const std::string& msg)
{
	return {{"jsonrpc", "2.0"}, {"id", id}, {"error", {{"code", code}, {"message", msg}}}};
}

/** returns null json for notifications (no response body) */
static json handleRpc (const json& req)
{
	const json id = req.contains ("id") ? req["id"] : json ();
	const std::string method = req.value ("method", "");
	const json params = req.value ("params", json::object ());
	const bool isNotification = !req.contains ("id");

	if (method == "initialize")
	{
		std::string proto = params.value ("protocolVersion", "2025-06-18");
		return {{"jsonrpc", "2.0"},
		        {"id", id},
		        {"result",
		         {{"protocolVersion", proto},
		          {"capabilities", {{"tools", {{"listChanged", false}}}}},
		          {"serverInfo", {{"name", "cubase-mcp"}, {"version", CUBASE_FLOW_VERSION_STR}}},
		          {"instructions",
		           "Controls the open Cubase 16 project through Cubase's project plug-in API (dialog-free). "
		           "Times are in seconds. Use export_mix to render a range and listen to it."}}}};
	}
	if (isNotification)
		return nullptr;
	if (method == "ping")
		return {{"jsonrpc", "2.0"}, {"id", id}, {"result", json::object ()}};
	if (method == "tools/list")
		return {{"jsonrpc", "2.0"}, {"id", id}, {"result", {{"tools", toolList ()}}}};
	if (method == "tools/call")
	{
		try
		{
			auto r = callTool (params.value ("name", ""), params.value ("arguments", json::object ()));
			return {{"jsonrpc", "2.0"}, {"id", id}, {"result", {{"content", r.content}, {"isError", r.isError}}}};
		}
		catch (const std::exception& e)
		{
			return {{"jsonrpc", "2.0"},
			        {"id", id},
			        {"result", {{"content", textResult (e.what ()).content}, {"isError", true}}}};
		}
	}
	return rpcError (id, -32601, "method not found: " + method);
}

//------------------------------------------------------------------------
// HTTP
//------------------------------------------------------------------------
static bool readRequest (int fd, std::string& method, std::string& path, std::string& body)
{
	std::string buf;
	char tmp[8192];
	size_t headerEnd = std::string::npos;
	while ((headerEnd = buf.find ("\r\n\r\n")) == std::string::npos)
	{
		ssize_t n = recv (fd, tmp, sizeof (tmp), 0);
		if (n <= 0 || buf.size () > 1 << 20)
			return false;
		buf.append (tmp, n);
	}
	std::istringstream hs (buf.substr (0, headerEnd));
	std::string line;
	std::getline (hs, line);
	std::istringstream rl (line);
	rl >> method >> path;
	size_t contentLength = 0;
	while (std::getline (hs, line))
	{
		auto colon = line.find (':');
		if (colon == std::string::npos)
			continue;
		std::string key = line.substr (0, colon);
		for (auto& c : key)
			c = (char)tolower (c);
		if (key == "content-length")
			contentLength = (size_t)strtoul (line.c_str () + colon + 1, nullptr, 10);
	}
	body = buf.substr (headerEnd + 4);
	while (body.size () < contentLength)
	{
		ssize_t n = recv (fd, tmp, sizeof (tmp), 0);
		if (n <= 0)
			return false;
		body.append (tmp, n);
	}
	return true;
}

static void sendResponse (int fd, int status, const char* reason, const std::string& contentType,
                          const std::string& body)
{
	std::ostringstream os;
	os << "HTTP/1.1 " << status << " " << reason << "\r\n";
	if (!contentType.empty ())
		os << "Content-Type: " << contentType << "\r\n";
	os << "Content-Length: " << body.size () << "\r\nConnection: close\r\n\r\n" << body;
	std::string s = os.str ();
	size_t off = 0;
	while (off < s.size ())
	{
		ssize_t n = send (fd, s.data () + off, s.size () - off, 0);
		if (n <= 0)
			break;
		off += n;
	}
}

static void handleConnection (int fd)
{
	std::string method, path, body;
	if (!readRequest (fd, method, path, body))
	{
		close (fd);
		return;
	}
	if (path.rfind ("/mcp", 0) != 0)
		sendResponse (fd, 404, "Not Found", "text/plain", "not found");
	else if (method == "GET")
		sendResponse (fd, 405, "Method Not Allowed", "text/plain", "SSE stream not supported");
	else if (method == "DELETE")
		sendResponse (fd, 200, "OK", "", "");
	else if (method != "POST")
		sendResponse (fd, 405, "Method Not Allowed", "text/plain", "");
	else
	{
		auto req = json::parse (body, nullptr, false);
		if (req.is_discarded ())
			sendResponse (fd, 400, "Bad Request", "application/json",
			              rpcError (nullptr, -32700, "parse error").dump ());
		else if (req.is_array ())
		{
			json out = json::array ();
			for (auto& r : req)
			{
				auto resp = handleRpc (r);
				if (!resp.is_null ())
					out.push_back (resp);
			}
			if (out.empty ())
				sendResponse (fd, 202, "Accepted", "", "");
			else
				sendResponse (fd, 200, "OK", "application/json", out.dump ());
		}
		else
		{
			auto resp = handleRpc (req);
			if (resp.is_null ())
				sendResponse (fd, 202, "Accepted", "", "");
			else
				sendResponse (fd, 200, "OK", "application/json", resp.dump ());
		}
	}
	close (fd);
}

//------------------------------------------------------------------------
struct Server
{
	std::mutex m;
	int refs = 0;
	int listenFd = -1;
	std::thread thread;
	std::atomic<bool> running {false};
};

static Server& server ()
{
	static Server s;
	return s;
}

static void acceptLoop (int fd)
{
	while (server ().running)
	{
		int c = accept (fd, nullptr, nullptr);
		if (c < 0)
		{
			if (!server ().running)
				break;
			continue;
		}
		std::thread (handleConnection, c).detach ();
	}
}

void mcpServerAcquire ()
{
	auto& s = server ();
	std::lock_guard<std::mutex> lock (s.m);
	if (s.refs++ > 0)
		return;
	int port = kDefaultPort;
	if (const char* e = getenv ("CUBASE_MCP_PORT") ? getenv ("CUBASE_MCP_PORT") : getenv ("CUBASE_FLOW_MCP_PORT"))
		port = atoi (e);
	int fd = socket (AF_INET, SOCK_STREAM, 0);
	int one = 1;
	setsockopt (fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof (one));
	sockaddr_in addr {};
	addr.sin_family = AF_INET;
	addr.sin_port = htons ((uint16_t)port);
	addr.sin_addr.s_addr = htonl (INADDR_LOOPBACK); // localhost only
	if (bind (fd, (sockaddr*)&addr, sizeof (addr)) != 0 || listen (fd, 16) != 0)
	{
		log ("MCP server: cannot listen on 127.0.0.1:%d (%s)", port, strerror (errno));
		close (fd);
		return;
	}
	s.listenFd = fd;
	s.running = true;
	s.thread = std::thread (acceptLoop, fd);
	log ("MCP server listening on http://127.0.0.1:%d/mcp", port);
}

void mcpServerRelease ()
{
	auto& s = server ();
	std::lock_guard<std::mutex> lock (s.m);
	if (--s.refs > 0 || s.listenFd < 0)
		return;
	s.running = false;
	shutdown (s.listenFd, SHUT_RDWR);
	close (s.listenFd);
	s.listenFd = -1;
	if (s.thread.joinable ())
		s.thread.join ();
	log ("MCP server stopped");
}

} // namespace CubaseFlow
