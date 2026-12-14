// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Johann-Peter Hartmann
#include "project_api.h"
#include "introspect.h"

#include "pluginterfaces/base/funknown.h"

#include <algorithm>
#include <mach-o/dyld.h>
#include <cmath>
#include <cstdio>
#include <functional>
#include <map>
#include <set>
#include <stdexcept>

using json = nlohmann::json;
using namespace Steinberg;

namespace CubaseMcp::ProjectApi {

//========================================================================
// Time map
//========================================================================
static double num (const json& v, double def)
{
	if (v.is_number ())
		return v.get<double> ();
	if (v.is_string ())
	{
		try { return std::stod (v.get<std::string> ()); } catch (...) {}
	}
	return def;
}

TimeMap TimeMap::fromCubase (const json& tempoResp, const json& sigResp)
{
	TimeMap m;
	auto events = [] (const json& r) {
		json ev = json::array ();
		if (r.contains ("response") && r["response"].contains ("track"))
			for (auto& t : r["response"]["track"])
				if (t.contains ("events"))
					for (auto& e : t["events"])
						ev.push_back (e);
		return ev;
	};
	for (auto& e : events (tempoResp))
		m.tempi.push_back ({num (e.value ("start_time", json (0.0)), 0), num (e.value ("tempo", json (120.0)), 120), 0});
	if (m.tempi.empty () || m.tempi.front ().sec > 0)
		m.tempi.insert (m.tempi.begin (), {0, m.tempi.empty () ? 120.0 : m.tempi.front ().bpm, 0});
	std::sort (m.tempi.begin (), m.tempi.end (), [] (auto& a, auto& b) { return a.sec < b.sec; });
	for (size_t i = 1; i < m.tempi.size (); ++i)
		m.tempi[i].beat = m.tempi[i - 1].beat + (m.tempi[i].sec - m.tempi[i - 1].sec) * m.tempi[i - 1].bpm / 60.0;

	for (auto& e : events (sigResp))
	{
		int n = (int)num (e.value ("numerator", json (4)), 4);
		int d = (int)num (e.value ("denominator", json (4)), 4);
		if (n <= 0 || d <= 0)
			continue;
		m.sigs.push_back ({m.secondsToBeats (num (e.value ("start_time", json (0.0)), 0)), n, d, 0});
	}
	if (m.sigs.empty () || m.sigs.front ().beat > 1e-9)
		m.sigs.insert (m.sigs.begin (), {0, m.sigs.empty () ? 4 : m.sigs.front ().num, m.sigs.empty () ? 4 : m.sigs.front ().den, 0});
	std::sort (m.sigs.begin (), m.sigs.end (), [] (auto& a, auto& b) { return a.beat < b.beat; });
	for (size_t i = 1; i < m.sigs.size (); ++i)
	{
		double len = m.sigs[i - 1].num * 4.0 / m.sigs[i - 1].den;
		m.sigs[i].bar = std::round (m.sigs[i - 1].bar + (m.sigs[i].beat - m.sigs[i - 1].beat) / len);
	}
	return m;
}

double TimeMap::secondsToBeats (double s) const
{
	const Tempo* t = &tempi.front ();
	for (auto& x : tempi)
		if (x.sec <= s)
			t = &x;
	return t->beat + (s - t->sec) * t->bpm / 60.0;
}

double TimeMap::beatsToSeconds (double b) const
{
	const Tempo* t = &tempi.front ();
	for (auto& x : tempi)
		if (x.beat <= b)
			t = &x;
	return t->sec + (b - t->beat) * 60.0 / t->bpm;
}

const TimeMap::Sig& TimeMap::sigAtBeats (double b) const
{
	const Sig* s = &sigs.front ();
	for (auto& x : sigs)
		if (x.beat <= b + 1e-9)
			s = &x;
	return *s;
}

double TimeMap::barLengthBeats (double beats) const
{
	auto& s = sigAtBeats (beats);
	return s.num * 4.0 / s.den;
}

double TimeMap::barStartBeats (double beats) const
{
	auto& s = sigAtBeats (beats);
	double len = s.num * 4.0 / s.den;
	return s.beat + std::floor ((beats - s.beat) / len + 1e-9) * len;
}

std::string TimeMap::format (double seconds) const
{
	double b = secondsToBeats (seconds);
	auto& s = sigAtBeats (b);
	double len = s.num * 4.0 / s.den;
	double rel = b - s.beat;
	double barsIn = std::floor (rel / len + 1e-9);
	double rem = rel - barsIn * len;
	double unit = 4.0 / s.den;
	double beatIdx = std::floor (rem / unit + 1e-9);
	double rem2 = rem - beatIdx * unit;
	double six = std::floor (rem2 / 0.25 + 1e-9);
	int ticks = (int)std::lround ((rem2 - six * 0.25) / 0.25 * 120.0);
	if (ticks >= 120)
		ticks = 119;
	char buf[64];
	snprintf (buf, sizeof (buf), "%d.%d.%d.%d", (int)(s.bar + barsIn) + 1, (int)beatIdx + 1, (int)six + 1, ticks);
	return buf;
}

double TimeMap::barToBeats (double bar, double beat, double sixteenth, double tick) const
{
	double b0 = bar - 1.0; // 0-based bar
	const Sig* s = &sigs.front ();
	for (auto& x : sigs)
		if (x.bar <= b0 + 1e-9)
			s = &x;
	double len = s->num * 4.0 / s->den;
	return s->beat + (b0 - s->bar) * len + (beat - 1) * (4.0 / s->den) + (sixteenth - 1) * 0.25 + tick / 480.0;
}

double TimeMap::parsePosition (const json& v) const
{
	if (v.is_number ())
		return beatsToSeconds (barToBeats (v.get<double> ()));
	if (!v.is_string ())
		throw std::runtime_error ("position must be a bar number, \"bar.beat.sixteenth.tick\" or \"<seconds>s\"");
	std::string s = v.get<std::string> ();
	s.erase (std::remove (s.begin (), s.end (), ' '), s.end ());
	if (s.empty ())
		throw std::runtime_error ("empty position");
	if (s.back () == 's')
		return std::stod (s.substr (0, s.size () - 1));
	double parts[4] = {1, 1, 1, 0};
	int n = 0;
	size_t start = 0;
	while (n < 4)
	{
		size_t dot = s.find ('.', start);
		std::string p = s.substr (start, dot == std::string::npos ? std::string::npos : dot - start);
		if (p.empty ())
			throw std::runtime_error ("bad position '" + s + "'");
		parts[n++] = std::stod (p);
		if (dot == std::string::npos)
			break;
		start = dot + 1;
	}
	return beatsToSeconds (barToBeats (parts[0], parts[1], parts[2], parts[3]));
}

json TimeMap::describe () const
{
	json t = json::array (), g = json::array ();
	for (auto& x : tempi)
		t.push_back ({{"at", format (x.sec)}, {"bpm", x.bpm}});
	for (auto& x : sigs)
		g.push_back ({{"bar", (int)x.bar + 1}, {"signature", std::to_string (x.num) + "/" + std::to_string (x.den)}});
	return {{"tempo", t}, {"time_signature", g}};
}

//========================================================================
// Pitch names
//========================================================================
std::string noteName (int p)
{
	static const char* n[] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
	if (p < 0 || p > 127)
		return "?";
	return std::string (n[p % 12]) + std::to_string (p / 12 - 2);
}

int parsePitch (const json& v)
{
	if (v.is_number_integer () || v.is_number ())
	{
		int p = (int)std::lround (v.get<double> ());
		if (p < 0 || p > 127)
			throw std::runtime_error ("pitch out of range 0..127");
		return p;
	}
	if (!v.is_string ())
		throw std::runtime_error ("pitch must be a MIDI number or a name like \"C3\" (C3 = 60)");
	std::string s = v.get<std::string> ();
	static const std::map<char, int> base = {{'C', 0}, {'D', 2}, {'E', 4}, {'F', 5}, {'G', 7}, {'A', 9}, {'B', 11}};
	if (s.empty () || !base.count ((char)toupper (s[0])))
		throw std::runtime_error ("bad note name '" + s + "'");
	int p = base.at ((char)toupper (s[0]));
	size_t i = 1;
	while (i < s.size () && (s[i] == '#' || s[i] == 'b'))
		p += s[i++] == '#' ? 1 : -1;
	if (i >= s.size ())
		throw std::runtime_error ("note name needs an octave, e.g. C3");
	int oct = std::stoi (s.substr (i));
	p += (oct + 2) * 12;
	if (p < 0 || p > 127)
		throw std::runtime_error ("pitch out of range");
	return p;
}

//========================================================================
// Cubase internal model access (all calls run on the main thread)
//========================================================================
namespace {

const TUID kHostClassesIID = INLINE_UID (0xEEC89683, 0x80DB4336, 0x9177273E, 0x138A763B);
const TUID kProjectInfoCID = INLINE_UID (0x3D7C2813, 0x8ABF4AAE, 0xA23A11BF, 0x37214C36); // MProject singleton
const TUID kProjectEditCID = INLINE_UID (0x3F322518, 0x90F4462A, 0xB9E9535C, 0x454C265E); // PProjectEdit
const TUID kMidiPartCID = INLINE_UID (0x127806AF, 0x826D4B67, 0xBB4E6A07, 0x48E32BC3);    // MMidiPartEvent
const TUID kMidiNoteCID = INLINE_UID (0x838CF1B8, 0x18004443, 0x8CA796B5, 0x3B9E1238);    // MMidiNote
const TUID kMidiControllerCID = INLINE_UID (0xFDFDD528, 0x39AC4721, 0x8AE561E2, 0xFCF7FF81);   // MMidiController (0xB0)
const TUID kMidiPitchBendCID = INLINE_UID (0xDECCA729, 0x42C74C79, 0xBEEC58CC, 0xD36AFDAF);    // MMidiPitchBend (0xE0)
const TUID kMidiAfterTouchCID = INLINE_UID (0x5B18C5B6, 0x6C2E45EA, 0xBF6A173E, 0x5D3FC6C3);   // MMidiAfterTouch (0xD0)
const TUID kMidiPolyPressureCID = INLINE_UID (0x2A5B2CA7, 0x495844B1, 0x95197905, 0xD815767B); // MMidiPolyPressure (0xA0)
const TUID kMidiProgramCID = INLINE_UID (0x353F16A7, 0x41F64D4F, 0xB3FF74ED, 0xC2AFD3FD);      // MMidiProgramChange (0xC0)
const TUID kProjectObject2IID = INLINE_UID (0x744BD8D2, 0x50424DB1, 0xB182EE91, 0x03928774);
const TUID kMidiEventIID = INLINE_UID (0x280D584E, 0x88EF43EC, 0x908F7C22, 0xAE6994FB);

template <typename R, typename... A>
R vcall (const void* obj, int slot, A... a)
{
	if (!obj)
		throw std::runtime_error ("internal: null object");
	using Fn = R (*) (const void*, A...);
	return ((Fn)(*(void* const* const*)obj)[slot]) (obj, a...);
}

struct IHostClassesRaw : FUnknown
{
	virtual tresult PLUGIN_API createInstance (const TUID cid, FUnknown** obj) = 0;
};

/** interface pointer without keeping an extra reference (the object is owned elsewhere) */
FUnknown* qiNoRef (FUnknown* o, const TUID iid)
{
	void* p = nullptr;
	if (!o || o->queryInterface (iid, &p) != kResultOk || !p)
		return nullptr;
	((FUnknown*)p)->release ();
	return (FUnknown*)p;
}

// slot numbers (see docs/cubase16-schnittstellen.md)
namespace Slot {
// IProjectInformation
constexpr int ProjectCount = 3, ProjectAt = 4 /* (int index) */, ActiveProject = 5;
// IProject4
constexpr int EditContext = 16, CreateTrack = 17;
// IProjectObject(2)
constexpr int Name = 10, SetName = 11, Children = 28;
constexpr int Start = 20, SetStart = 21, Length = 22, End = 24, SetEnd = 25;
// IProjectIterator
constexpr int Next = 3, First = 5;
// IProjectEdit
constexpr int Commit = 4, Insert = 5, Remove = 6, InsertTime = 11, DeleteTime = 12;
// IMidiEvent
constexpr int Channel = 4, Pitch = 6, SetPitch = 7, Velocity = 8, SetVelocity = 9;
// IMidiPart
constexpr int InitContent = 7;
} // namespace Slot

enum class Kind { Track, Folder, MidiPart, AudioPart, Note, Other };

struct Node
{
	FUnknown* po = nullptr; // IProjectObject2
	std::string cls;
	Kind kind = Kind::Other;
	std::string type; // track type
	Node* parent = nullptr;
	std::vector<Node> kids;
};

std::string utf8 (const char16_t* s)
{
	std::string out;
	if (!s)
		return out;
	for (int i = 0; s[i] && i < 1024; ++i)
	{
		uint32_t c = s[i];
		if (c >= 0xD800 && c <= 0xDBFF && s[i + 1] >= 0xDC00 && s[i + 1] <= 0xDFFF)
			c = 0x10000 + ((c - 0xD800) << 10) + (s[++i] - 0xDC00);
		if (c < 0x80)
			out += (char)c;
		else if (c < 0x800)
			out += (char)(0xC0 | (c >> 6)), out += (char)(0x80 | (c & 0x3F));
		else if (c < 0x10000)
			out += (char)(0xE0 | (c >> 12)), out += (char)(0x80 | ((c >> 6) & 0x3F)), out += (char)(0x80 | (c & 0x3F));
		else
			out += (char)(0xF0 | (c >> 18)), out += (char)(0x80 | ((c >> 12) & 0x3F)),
			    out += (char)(0x80 | ((c >> 6) & 0x3F)), out += (char)(0x80 | (c & 0x3F));
	}
	return out;
}

std::u16string utf16 (const std::string& s)
{
	std::u16string out;
	for (size_t i = 0; i < s.size ();)
	{
		uint32_t c = (unsigned char)s[i];
		int n = c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
		if (n > 1)
		{
			c &= (0xFF >> (n + 1));
			for (int k = 1; k < n && i + k < s.size (); ++k)
				c = (c << 6) | ((unsigned char)s[i + k] & 0x3F);
		}
		i += n;
		if (c >= 0x10000)
		{
			c -= 0x10000;
			out += (char16_t)(0xD800 + (c >> 10));
			out += (char16_t)(0xDC00 + (c & 0x3FF));
		}
		else
			out += (char16_t)c;
	}
	return out;
}

std::string idOf (const char* prefix, const void* p)
{
	char b[48];
	snprintf (b, sizeof (b), "%s%llx", prefix, (unsigned long long)(uintptr_t)p);
	return b;
}

struct Session
{
	IHostClassesRaw* hc = nullptr;
	FUnknown* project = nullptr; // IProject4 of the active project (MRoot)
	FUnknown* rootPO = nullptr;
	Node root;

	Session ()
	{
		auto ctx = Introspect::lookup ("context");
		if (!ctx || ctx->queryInterface (kHostClassesIID, (void**)&hc) != kResultOk || !hc)
			throw std::runtime_error ("Cubase host interfaces not available (is the extension active?)");
		FUnknown* info = create (kProjectInfoCID);
		project = vcall<FUnknown*> (info, Slot::ActiveProject);
		if (!project && vcall<int32> (info, Slot::ProjectCount) > 0)
			project = vcall<FUnknown*> (info, Slot::ProjectAt, (int32)0);
		// MProject is a process-wide singleton: keep the reference rather than risk an over-release
		if (!project)
			throw std::runtime_error ("no active project");
		rootPO = qiNoRef (project, kProjectObject2IID);
		if (!rootPO)
			throw std::runtime_error ("internal: project object interface missing");
		root.po = rootPO;
		root.cls = "MRoot";
		build (root, 0);
	}
	~Session ()
	{
		if (hc)
			hc->release ();
	}

	FUnknown* create (const TUID cid)
	{
		FUnknown* o = nullptr;
		if (hc->createInstance (cid, &o) != kResultOk || !o)
			throw std::runtime_error ("internal: could not create host object");
		return o;
	}

	static Kind kindOf (const std::string& cls, std::string& type)
	{
		auto ends = [&] (const char* s) { return cls.size () >= strlen (s) && cls.compare (cls.size () - strlen (s), std::string::npos, s) == 0; };
		if (ends ("MFolderTrack")) { type = "folder"; return Kind::Folder; }
		if (ends ("MMidiTrackEvent")) { type = "midi"; return Kind::Track; }
		if (ends ("MInstrumentTrackEvent")) { type = "instrument"; return Kind::Track; }
		if (ends ("MAudioTrackEvent")) { type = "audio"; return Kind::Track; }
		if (ends ("MDeviceTrackEvent")) { type = "device"; return Kind::Track; } // refined in build ()
		if (ends ("TrackEvent") || ends ("Track")) { type = cls.substr (cls.rfind (':') + 1); return Kind::Track; }
		if (ends ("MMidiPartEvent")) return Kind::MidiPart;
		if (ends ("MAudioEvent") || ends ("MAudioPartEvent")) return Kind::AudioPart;
		if (ends ("MMidiNote")) return Kind::Note;
		return Kind::Other;
	}

	static std::vector<FUnknown*> children (FUnknown* po)
	{
		std::vector<FUnknown*> out;
		auto it = vcall<FUnknown*> (po, Slot::Children);
		if (!it)
			return out;
		vcall<void> (it, Slot::First);
		for (int i = 0; i < 200000; ++i)
		{
			auto c = vcall<FUnknown*> (it, Slot::Next);
			if (!c)
				break;
			out.push_back (c);
		}
		it->release ();
		return out;
	}

	/** Mixer channel tracks (MDeviceTrackEvent): "group", "fx", "vca" ... from the channel class. */
	static std::string deviceType (FUnknown* po)
	{
		void* itrack = Introspect::subobject (po, "Steinberg::ITrack");
		void* ch = itrack ? vcall<void*> (itrack, 7) : nullptr;
		std::string cls = ch ? Introspect::className (ch) : "";
		if (cls.find ("GroupChannel") != std::string::npos)
			return "group";
		if (cls.find ("FxChannel") != std::string::npos)
			return "fx";
		if (cls.find ("VCA") != std::string::npos || cls.find ("Vca") != std::string::npos)
			return "vca";
		if (cls.find ("Output") != std::string::npos)
			return "output";
		if (cls.find ("Input") != std::string::npos)
			return "input";
		return "channel";
	}

	void build (Node& n, int depth)
	{
		if (depth > 6)
			return;
		for (auto c : children (n.po))
		{
			Node k;
			k.po = c;
			k.cls = Introspect::className (c);
			k.kind = kindOf (k.cls, k.type);
			if (k.type == "device")
				k.type = deviceType (c);
			k.parent = &n;
			n.kids.push_back (std::move (k));
		}
		for (auto& k : n.kids)
		{
			k.parent = &n;
			// descend into folders and tracks (parts); parts' notes are read on demand
			if (k.kind == Kind::Folder || k.kind == Kind::Track)
				build (k, depth + 1);
		}
	}

	void tracks (Node& n, std::vector<Node*>& out)
	{
		for (auto& k : n.kids)
		{
			if (k.kind == Kind::Track || k.kind == Kind::Folder)
				out.push_back (&k);
			if (k.kind == Kind::Folder)
				tracks (k, out);
		}
	}
	std::vector<Node*> tracks ()
	{
		std::vector<Node*> v;
		tracks (root, v);
		return v;
	}

	Node& track (const json& sel)
	{
		auto all = tracks ();
		if (sel.is_number ())
		{
			int i = sel.get<int> ();
			if (i < 1 || i > (int)all.size ())
				throw std::runtime_error ("track index out of range (1.." + std::to_string (all.size ()) + ")");
			return *all[i - 1];
		}
		if (!sel.is_string ())
			throw std::runtime_error ("track: give its id, 1-based index or name");
		std::string s = sel.get<std::string> ();
		for (auto t : all)
			if (idOf ("trk_", t->po) == s)
				return *t;
		auto lower = [] (std::string x) { for (auto& c : x) c = (char)tolower ((unsigned char)c); return x; };
		Node* found = nullptr;
		for (auto t : all)
			if (lower (name (t->po)) == lower (s))
			{
				if (found)
					throw std::runtime_error ("track name '" + s + "' is ambiguous; use the id");
				found = t;
			}
		if (!found)
			throw std::runtime_error ("no track '" + s + "'");
		return *found;
	}

	/** name of a track (IProjectObject slot 10 returns its UTF-16 name; not valid for parts) */
	static std::string name (FUnknown* po)
	{
		auto p = vcall<const char16_t*> (po, Slot::Name);
		char16_t buf[257] = {0};
		if (!p)
			return {};
		for (int i = 0; i < 256; ++i)
		{
			if (!Introspect::readSafe (p + i, &buf[i], sizeof (char16_t)))
				return {};
			if (!buf[i])
				break;
			if (buf[i] < 0x20 || (buf[i] >= 0xDC00 && buf[i] <= 0xDFFF && (i == 0 || buf[i - 1] < 0xD800 || buf[i - 1] > 0xDBFF)))
				return {}; // not a string
		}
		return utf8 (buf);
	}

	FUnknown* context (FUnknown* eventOrNull)
	{
		auto c = vcall<FUnknown*> (project, Slot::EditContext, eventOrNull);
		if (!c)
			throw std::runtime_error ("internal: no edit context");
		return c;
	}

	static double start (FUnknown* po, FUnknown* ctx) { return vcall<double> (po, Slot::Start, ctx); }
	static double end (FUnknown* po, FUnknown* ctx) { return vcall<double> (po, Slot::End, ctx); }
};

/** one Cubase undo step */
struct Edit
{
	Session& s;
	FUnknown* e;
	int changes = 0;
	explicit Edit (Session& ss) : s (ss), e (ss.create (kProjectEditCID)) {}
	~Edit () { if (e) e->release (); }
	void insert (FUnknown* ctx, FUnknown* obj)
	{
		if (vcall<int32> (e, Slot::Insert, ctx, obj) != 0)
			throw std::runtime_error ("Cubase refused to insert the object");
		++changes;
	}
	void remove (FUnknown* ctx, FUnknown* obj)
	{
		if (vcall<int32> (e, Slot::Remove, ctx, obj) != 0)
			throw std::runtime_error ("Cubase refused to remove the object");
		++changes;
	}
	void setStart (FUnknown* po, FUnknown* ctx, double t) { vcall<int32> (po, Slot::SetStart, ctx, t, e); ++changes; }
	void setEnd (FUnknown* po, FUnknown* ctx, double t) { vcall<int32> (po, Slot::SetEnd, ctx, t, e); ++changes; }
	void setVelocity (FUnknown* me, FUnknown* ctx, int v) { vcall<int32> (me, Slot::SetVelocity, ctx, (int32)v, e); ++changes; }
	void setName (FUnknown* po, FUnknown* ctx, const std::string& n)
	{
		auto u = utf16 (n);
		vcall<int32> (po, Slot::SetName, ctx, u.c_str (), e);
		++changes;
	}
	void insertTime (double from, double to) { vcall<int32> (e, Slot::InsertTime, s.project, from, to); ++changes; }
	void deleteTime (double from, double to, bool shift) { vcall<int32> (e, Slot::DeleteTime, s.project, (int32)(shift ? 1 : 0), from, to); ++changes; }
	void commit (const std::string& label)
	{
		if (changes)
			vcall<void> (e, Slot::Commit, s.project, label.c_str ());
		changes = 0;
	}
};

struct NoteData
{
	int pitch = 60, velocity = 100, channel = 0;
	double start = 0, end = 0; // seconds
};

NoteData readNote (FUnknown* npo, FUnknown* ctx)
{
	NoteData d;
	auto me = qiNoRef (npo, kMidiEventIID);
	if (!me)
		throw std::runtime_error ("internal: note without MIDI event interface");
	d.pitch = vcall<uint16> (me, Slot::Pitch, ctx) & 0x7F;
	d.velocity = vcall<int32> (me, Slot::Velocity, ctx);
	d.channel = vcall<uint8> (me, Slot::Channel, ctx) & 0x0F;
	d.start = Session::start (npo, ctx);
	d.end = Session::end (npo, ctx);
	return d;
}

/** a new note object, fully set up but not yet inserted */
FUnknown* makeNote (Session& s, FUnknown* partCtx, const NoteData& d)
{
	FUnknown* me = s.create (kMidiNoteCID); // IMidiEvent; owned by the part after insertion
	vcall<int32> (me, Slot::SetPitch, partCtx, (int32)d.pitch, (FUnknown*)nullptr);
	vcall<int32> (me, Slot::SetVelocity, partCtx, (int32)std::clamp (d.velocity, 1, 127), (FUnknown*)nullptr);
	if (d.channel)
		vcall<int32> (me, 5, partCtx, (int32)d.channel, (FUnknown*)nullptr);
	auto po = qiNoRef (me, kProjectObject2IID);
	vcall<int32> (po, Slot::SetStart, partCtx, d.start, (FUnknown*)nullptr);
	vcall<int32> (po, Slot::SetEnd, partCtx, d.end, (FUnknown*)nullptr);
	return me;
}

/** event types inside a MIDI part */
enum class Ev { Note, CC, PitchBend, Aftertouch, PolyPressure, Program, Other };

Ev evType (FUnknown* po)
{
	std::string c = Introspect::className (po);
	auto ends = [&] (const char* x) { return c.size () >= strlen (x) && c.compare (c.size () - strlen (x), std::string::npos, x) == 0; };
	if (ends ("MMidiNote")) return Ev::Note;
	if (ends ("MMidiController")) return Ev::CC;
	if (ends ("MMidiPitchBend")) return Ev::PitchBend;
	if (ends ("MMidiAfterTouch")) return Ev::Aftertouch;
	if (ends ("MMidiPolyPressure")) return Ev::PolyPressure;
	if (ends ("MMidiProgramChange")) return Ev::Program;
	return Ev::Other;
}

std::vector<FUnknown*> eventsOf (FUnknown* part, Ev type)
{
	std::vector<FUnknown*> v;
	for (auto c : Session::children (part))
		if (evType (c) == type)
			v.push_back (c);
	return v;
}
std::vector<FUnknown*> notesOf (FUnknown* part) { return eventsOf (part, Ev::Note); }

json noteJson (Session& s, FUnknown* npo, const NoteData& d, const TimeMap& tm, double anchorBeats)
{
	(void)s;
	double sb = tm.secondsToBeats (d.start), eb = tm.secondsToBeats (d.end);
	auto r3 = [] (double x) { return std::round (x * 1000.0) / 1000.0; };
	return {{"id", idOf ("note_", npo)},
	        {"pitch", d.pitch},
	        {"name", noteName (d.pitch)},
	        {"pos", tm.format (d.start)},
	        {"start", r3 (sb - anchorBeats)},
	        {"length", r3 (eb - sb)},
	        {"velocity", d.velocity},
	        {"channel", d.channel + 1}};
}

json partJson (Session& s, Node& p, FUnknown* trackCtx, const TimeMap& tm)
{
	double a = Session::start (p.po, trackCtx), b = Session::end (p.po, trackCtx);
	json j = {{"id", idOf ("prt_", p.po)},
	          {"type", p.kind == Kind::MidiPart ? "midi" : "audio"},
	          {"start", tm.format (a)},
	          {"end", tm.format (b)},
	          {"start_s", std::round (a * 1000) / 1000},
	          {"end_s", std::round (b * 1000) / 1000}};
	if (p.kind == Kind::MidiPart)
	{
		int notes = 0, other = 0;
		for (auto c : Session::children (p.po))
			(evType (c) == Ev::Note ? notes : other)++;
		j["notes"] = notes;
		if (other)
			j["controller_events"] = other;
	}
	(void)s;
	return j;
}

std::string trackType (const Node& t) { return t.kind == Kind::Folder ? "folder" : t.type; }

json run (const std::function<json ()>& fn)
{
	json out;
	std::string err;
	bool ok = Introspect::runGuarded ([&] { out = fn (); }, err);
	if (!ok)
		return {{"error", err}};
	return out;
}

Node* findPart (Session& s, const std::string& id, Node** trackOut)
{
	for (auto t : s.tracks ())
		for (auto& p : t->kids)
			if (idOf ("prt_", p.po) == id)
			{
				if (trackOut)
					*trackOut = t;
				return &p;
			}
	return nullptr;
}

std::vector<Node*> midiParts (Node& t)
{
	std::vector<Node*> v;
	for (auto& p : t.kids)
		if (p.kind == Kind::MidiPart)
			v.push_back (&p);
	return v;
}

/** The MIDI part for writing at [startS, rangeEnd): the part containing startS, else one ending exactly there
    (to be extended), else a new part on bar lines (its own undo step). Returns its IProjectObject2. */
FUnknown* targetPart (Session& s, Node& t, double startS, double rangeEndB, const TimeMap& tm, bool& created)
{
	auto tctx = s.context (t.po);
	created = false;
	for (auto p : midiParts (t))
		if (Session::start (p->po, tctx) <= startS + 1e-9 && startS < Session::end (p->po, tctx) - 1e-9)
			return p->po;
	for (auto p : midiParts (t))
		if (std::fabs (Session::end (p->po, tctx) - startS) < 1e-6)
			return p->po;
	double startB = tm.secondsToBeats (startS);
	double ps = tm.barStartBeats (startB);
	double pe = tm.barStartBeats (rangeEndB - 1e-6);
	pe += tm.barLengthBeats (pe);
	FUnknown* mp = s.create (kMidiPartCID); // IMidiPart
	vcall<int32> (mp, Slot::InitContent, (FUnknown*)nullptr, mp);
	FUnknown* part = qiNoRef (mp, kProjectObject2IID);
	vcall<int32> (part, Slot::SetStart, tctx, tm.beatsToSeconds (ps), (FUnknown*)nullptr);
	vcall<int32> (part, Slot::SetEnd, tctx, tm.beatsToSeconds (pe), (FUnknown*)nullptr);
	Edit e (s);
	e.insert (tctx, mp);
	e.commit ("MCP: MIDI-Part anlegen");
	created = true;
	return part;
}

void requireMidiTrack (Node& t)
{
	if (t.kind != Kind::Track || (t.type != "midi" && t.type != "instrument"))
		throw std::runtime_error ("track '" + Session::name (t.po) + "' is not a MIDI/instrument track");
}

} // namespace

//========================================================================
// Tools
//========================================================================
json overview (const TimeMap& tm)
{
	return run ([&] {
		Session s;
		json tracks = json::array ();
		int idx = 0;
		for (auto t : s.tracks ())
		{
			++idx;
			json tj = {{"index", idx}, {"id", idOf ("trk_", t->po)}, {"name", Session::name (t->po)}, {"type", trackType (*t)}};
			if (t->parent && t->parent != &s.root)
				tj["folder"] = Session::name (t->parent->po);
			if (t->kind == Kind::Track)
			{
				auto ctx = s.context (t->po);
				json parts = json::array ();
				for (auto& p : t->kids)
					if (p.kind == Kind::MidiPart || p.kind == Kind::AudioPart)
						parts.push_back (partJson (s, p, ctx, tm));
				tj["parts"] = parts;
			}
			tracks.push_back (tj);
		}
		json j = tm.describe ();
		j["tracks"] = tracks;
		return j;
	});
}

json getNotes (const json& args, const TimeMap& tm)
{
	return run ([&] {
		Session s;
		Node& t = s.track (args.value ("track", json ()));
		double from = args.contains ("from") ? tm.parsePosition (args["from"]) : -1e18;
		double to = args.contains ("to") ? tm.parsePosition (args["to"]) : 1e18;
		double anchor = args.contains ("from") ? tm.secondsToBeats (from) : 0.0;
		auto tctx = s.context (t.po);
		json parts = json::array ();
		int total = 0;
		for (auto p : midiParts (t))
		{
			double ps = Session::start (p->po, tctx), pe = Session::end (p->po, tctx);
			if (pe <= from || ps >= to)
				continue;
			auto pctx = s.context (p->po);
			json notes = json::array ();
			for (auto n : notesOf (p->po))
			{
				auto d = readNote (n, pctx);
				if (d.start < from || d.start >= to)
					continue;
				notes.push_back (noteJson (s, n, d, tm, anchor));
			}
			std::sort (notes.begin (), notes.end (), [] (auto& a, auto& b) {
				return a["start"].template get<double> () < b["start"].template get<double> () ||
				       (a["start"] == b["start"] && a["pitch"].template get<int> () < b["pitch"].template get<int> ());
			});
			total += (int)notes.size ();
			json pj = partJson (s, *p, tctx, tm);
			pj["notes"] = notes;
			parts.push_back (pj);
		}
		return json {{"track", Session::name (t.po)},
		             {"track_id", idOf ("trk_", t.po)},
		             {"anchor", args.contains ("from") ? tm.format (from) : "1.1.1.0"},
		             {"note_count", total},
		             {"parts", parts}};
	});
}

json writeNotes (const json& args, const TimeMap& tm)
{
	return run ([&] {
		Session s;
		Node& t = s.track (args.value ("track", json ()));
		if (t.kind != Kind::Track || (t.type != "midi" && t.type != "instrument"))
			throw std::runtime_error ("track '" + Session::name (t.po) + "' is not a MIDI/instrument track");
		double startS = tm.parsePosition (args.value ("start", json (1)));
		double startB = tm.secondsToBeats (startS);
		std::string mode = args.value ("mode", "add");
		if (mode != "add" && mode != "replace")
			throw std::runtime_error ("mode must be 'add' or 'replace'");
		json notesIn = args.value ("notes", json::array ());

		std::vector<NoteData> notes;
		double maxEndB = startB;
		for (auto& n : notesIn)
		{
			NoteData d;
			d.pitch = parsePitch (n.value ("pitch", json ()));
			d.velocity = (int)num (n.value ("velocity", json (100)), 100);
			d.channel = std::clamp ((int)num (n.value ("channel", json (1)), 1) - 1, 0, 15);
			double sb = n.contains ("pos") ? tm.secondsToBeats (tm.parsePosition (n["pos"])) : startB + num (n.value ("start", json (0)), 0);
			double len = num (n.value ("length", json (1)), 1);
			if (len <= 0)
				throw std::runtime_error ("note length must be > 0 beats");
			d.start = tm.beatsToSeconds (sb);
			d.end = tm.beatsToSeconds (sb + len);
			maxEndB = std::max (maxEndB, sb + len);
			notes.push_back (d);
		}
		double rangeEndB = args.contains ("length") ? startB + num (args["length"], 0) : maxEndB;
		if (rangeEndB <= startB)
			rangeEndB = startB + tm.barLengthBeats (startB);
		double rangeEndS = tm.beatsToSeconds (rangeEndB);

		auto tctx = s.context (t.po);
		bool created = false;
		FUnknown* part = targetPart (s, t, startS, rangeEndB, tm, created);
		auto pctx = s.context (part);
		Edit e (s);
		if (Session::end (part, tctx) < rangeEndS - 1e-9)
			e.setEnd (part, tctx, tm.beatsToSeconds (tm.barStartBeats (rangeEndB - 1e-6) + tm.barLengthBeats (rangeEndB - 1e-6)));
		int removed = 0;
		if (mode == "replace")
			for (auto n : notesOf (part))
			{
				auto d = readNote (n, pctx);
				if (d.start >= startS - 1e-9 && d.start < rangeEndS - 1e-9)
				{
					e.remove (pctx, n);
					++removed;
				}
			}
		json ids = json::array ();
		for (auto& d : notes)
		{
			FUnknown* me = makeNote (s, pctx, d);
			e.insert (pctx, me);
			ids.push_back (idOf ("note_", qiNoRef (me, kProjectObject2IID)));
		}
		e.commit (mode == "replace" ? "MCP: Noten ersetzen" : "MCP: Noten schreiben");
		return json {{"track", Session::name (t.po)},
		             {"part_id", idOf ("prt_", part)},
		             {"part_created", created},
		             {"range", {tm.format (startS), tm.format (rangeEndS)}},
		             {"added", (int)notes.size ()},
		             {"removed", removed},
		             {"note_ids", ids},
		             {"undo_steps", created ? 2 : 1}};
	});
}

json editNotes (const json& args, const TimeMap& tm)
{
	return run ([&] {
		Session s;
		// index all notes of all MIDI parts: id -> (note, part)
		struct Ref { FUnknown* note; FUnknown* part; };
		std::map<std::string, Ref> notes;
		for (auto t : s.tracks ())
			for (auto p : midiParts (*t))
				for (auto n : notesOf (p->po))
					notes[idOf ("note_", n)] = {n, p->po};
		auto get = [&] (const json& id) -> Ref& {
			auto it = notes.find (id.is_string () ? id.get<std::string> () : "");
			if (it == notes.end ())
				throw std::runtime_error ("unknown note id " + id.dump () + " (ids change when a note is replaced; re-read with get_notes)");
			return it->second;
		};
		Edit e (s);
		int changed = 0, deleted = 0;
		json newIds = json::object ();
		for (auto& id : args.value ("delete", json::array ()))
		{
			auto& r = get (id);
			e.remove (s.context (r.part), r.note);
			++deleted;
		}
		for (auto& c : args.value ("changes", json::array ()))
		{
			auto& r = get (c.value ("id", json ()));
			auto pctx = s.context (r.part);
			auto d = readNote (r.note, pctx);
			NoteData nd = d;
			if (c.contains ("pitch"))
				nd.pitch = parsePitch (c["pitch"]);
			if (c.contains ("transpose"))
				nd.pitch = std::clamp (nd.pitch + (int)num (c["transpose"], 0), 0, 127);
			if (c.contains ("velocity"))
				nd.velocity = std::clamp ((int)num (c["velocity"], d.velocity), 1, 127);
			double sb = tm.secondsToBeats (d.start), lenB = tm.secondsToBeats (d.end) - sb;
			if (c.contains ("pos"))
				sb = tm.secondsToBeats (tm.parsePosition (c["pos"]));
			if (c.contains ("move"))
				sb += num (c["move"], 0);
			if (c.contains ("length"))
				lenB = num (c["length"], lenB);
			if (lenB <= 0)
				throw std::runtime_error ("note length must be > 0 beats");
			nd.start = tm.beatsToSeconds (sb);
			nd.end = tm.beatsToSeconds (sb + lenB);
			bool onlyVelocity = nd.pitch == d.pitch && std::fabs (nd.start - d.start) < 1e-9 && std::fabs (nd.end - d.end) < 1e-9;
			if (onlyVelocity)
			{
				if (nd.velocity != d.velocity)
					e.setVelocity (qiNoRef (r.note, kMidiEventIID), pctx, nd.velocity);
			}
			else
			{
				// replace the note in the same undo step (pitch has no undoable setter in Cubase)
				FUnknown* me = makeNote (s, pctx, nd);
				e.remove (pctx, r.note);
				e.insert (pctx, me);
				newIds[c["id"].get<std::string> ()] = idOf ("note_", qiNoRef (me, kProjectObject2IID));
			}
			++changed;
		}
		e.commit ("MCP: Noten bearbeiten");
		return json {{"changed", changed}, {"deleted", deleted}, {"replaced_ids", newIds}};
	});
}

//------------------------------------------------------------------------
// Group channels: created the way Cubase's own folder-group service does it
//------------------------------------------------------------------------
namespace {

/** A non-virtual Cubase 16 function, called only if its first 32 bytes match the build it
 *  was analysed in (docs/internals.md, "Group channels"). Another build is refused, never guessed. */
struct InternalFn
{
	uint64_t addr; // static address in the Cubase executable
	const char* sig;
};
constexpr InternalFn kMacroCtor {0x1008686b0, "f44fbea9fd7b01a9fd430091f30300aa628b9094340080521438007908b801b0"};
constexpr InternalFn kFolderCreateTrack {0x100a5fa40, "fc6fbba9f85f01a9f65702a9f44f03a9fd7b04a9fd030191ffc308d1f40303aa"};
constexpr InternalFn kRegisterCommand {0x100866d70, "f657bda9f44f01a9fd7b02a9fd830091f40302aaf50301aaf60300aa00188052"};
constexpr InternalFn kProjectOfTrack {0x1008a7f14, "f44fbea9fd7b01a9fd430091f30300aa080040f9082d41f900013fd6680240f9"};
constexpr InternalFn kResourceString {0x103212ebc, "f44fbea9fd7b01a9fd430091f30300aa000440f9800000b4fd7b41a9f44fc2a8"};
constexpr uint64_t kAddTrackUndoName = 0x104b46f60; // string resource the Add Track dialog names its undo step with

uint64_t cubaseSlide ()
{
	const char* name = _dyld_get_image_name (0);
	if (!name || !strstr (name, "Cubase"))
		throw std::runtime_error ("internal: main image is not Cubase");
	return (uint64_t)_dyld_get_image_vmaddr_slide (0);
}

void* internalFn (const InternalFn& f)
{
	void* p = (void*)(f.addr + cubaseSlide ());
	unsigned char got[32];
	if (!Introspect::readSafe (p, got, sizeof (got)))
		throw std::runtime_error ("internal: Cubase code not readable");
	for (int i = 0; i < 32; ++i)
		if (got[i] != (unsigned char)strtoul (std::string (f.sig + 2 * i, 2).c_str (), nullptr, 16))
			throw std::runtime_error ("this Cubase build differs from the one cubase-mcp was built against; "
			                          "group channels cannot be created safely here");
	return p;
}

/** Most derived object of a Steinberg interface pointer (RTTI offset-to-top). */
void* objectTop (FUnknown* iface)
{
	void** vptr = *(void***)iface;
	int64_t offsetToTop = 0;
	if (!Introspect::readSafe (vptr - 2, &offsetToTop, sizeof (offsetToTop)))
		throw std::runtime_error ("internal: unreadable vtable");
	return (char*)iface + offsetToTop;
}

bool isGroupTrack (const Node& n)
{
	return n.kind == Kind::Track && n.type == "group";
}

/** Create a group channel track in folder (MFolderTrack, most derived) as one undo step.
 *  Mirrors FolderGroup::Services::createTrack's caller: new MMacroCommand, createTrack(group,
 *  folder, default configuration, macro), register the macro with the project's command manager.
 *  The configuration comes from the folder: output = the folder's group channel or the default
 *  output, channel format of that output. Returns the new MTrackEvent (most derived) or nullptr. */
void* createGroupIn (void* folderTop, const std::function<void (void* track)>& beforeRegister)
{
	using MacroCtor = void* (*) (void*);
	using CreateTrack = void* (*) (uint64_t, void*, void*, void*);
	using ProjectOf = void* (*) (void*);
	using ResString = void* (*) (void*);
	using Register = uint64_t (*) (void*, void*, void*);
	auto ctor = (MacroCtor)internalFn (kMacroCtor);
	auto create = (CreateTrack)internalFn (kFolderCreateTrack);
	auto projectOf = (ProjectOf)internalFn (kProjectOfTrack);
	auto resString = (ResString)internalFn (kResourceString);
	auto reg = (Register)internalFn (kRegisterCommand);

	void* macro = ::operator new (0x48);
	ctor (macro);
	void* track = create (1, folderTop, nullptr, macro); // performs the macro's commands
	if (track)
		beforeRegister (track);
	void* project = projectOf (folderTop);
	void* undoName = resString ((void*)(kAddTrackUndoName + cubaseSlide ()));
	reg (macro, undoName, project); // registers the executed macro as one undo step
	((FUnknown*)macro)->release ();
	return track;
}

} // namespace

json addTrack (const json& args)
{
	return run ([&] {
		Session s;
		std::string type = args.value ("type", "midi");
		if (type == "group")
		{
			// createTrack("group") + insert gives a channel the audio engine never processes:
			// use Cubase's own creation path, inside the folder that already holds group channels.
			Node* folder = nullptr;
			for (auto& k : s.root.kids)
				if (k.kind == Kind::Folder)
					for (auto& c : k.kids)
						if (!folder && isGroupTrack (c))
							folder = &k;
			int steps = 1;
			FUnknown* folderPo = folder ? folder->po : nullptr;
			FUnknown* rctx = s.context (nullptr);
			if (!folderPo)
			{
				// no group channel yet: a new folder "Gruppen" holds it (and later ones)
				FUnknown* f = vcall<FUnknown*> (s.project, Slot::CreateTrack, "folder");
				if (!f)
					throw std::runtime_error ("Cubase could not create a folder track");
				folderPo = qiNoRef (f, kProjectObject2IID);
				auto u = utf16 ("Gruppen");
				vcall<int32> (folderPo, Slot::SetName, rctx, u.c_str (), (FUnknown*)nullptr);
				Edit e (s);
				e.insert (rctx, f);
				e.commit ("MCP: Spur anlegen");
				++steps;
			}
			std::string name = args.value ("name", "");
			FUnknown* po = nullptr;
			void* trackTop = createGroupIn (objectTop (folderPo), [&] (void* top) {
				po = (FUnknown*)Introspect::subobject (top, "Steinberg::IProjectObject2");
				if (po && !name.empty ()) // named before the undo step is registered: part of it
				{
					auto u = utf16 (name);
					vcall<int32> (po, Slot::SetName, rctx, u.c_str (), (FUnknown*)nullptr);
				}
			});
			if (!trackTop || !po)
				throw std::runtime_error ("Cubase did not create the group channel");
			json out = {{"id", idOf ("trk_", po)}, {"type", type}, {"name", Session::name (po)},
			            {"folder", Session::name (folderPo)}, {"undo_steps", steps}};
			return out;
		}
		static const std::map<std::string, const char*> cls = {
		    {"midi", "midi"}, {"audio", "audio"}, {"folder", "folder"}, {"instrument", "instrument"}, {"group", "group"}};
		if (!cls.count (type))
			throw std::runtime_error ("type must be one of midi, audio, instrument, folder, group");
		FUnknown* trk = vcall<FUnknown*> (s.project, Slot::CreateTrack, cls.at (type));
		if (!trk)
			throw std::runtime_error ("Cubase could not create a '" + type + "' track");
		auto po = qiNoRef (trk, kProjectObject2IID);
		auto rctx = s.context (nullptr);
		std::string name = args.value ("name", "");
		if (!name.empty ())
		{
			auto u = utf16 (name);
			vcall<int32> (po, Slot::SetName, rctx, u.c_str (), (FUnknown*)nullptr);
		}
		Edit e (s);
		e.insert (rctx, trk);
		e.commit ("MCP: Spur anlegen");
		return json {{"id", idOf ("trk_", po)}, {"type", type}, {"name", Session::name (po)}};
	});
}

json updateTrack (const json& args)
{
	return run ([&] {
		Session s;
		Node& t = s.track (args.value ("track", json ()));
		std::string before = Session::name (t.po);
		Edit e (s);
		if (args.value ("delete", false))
		{
			FUnknown* pctx = (t.parent && t.parent != &s.root) ? s.context (t.parent->po) : s.context (nullptr);
			e.remove (pctx, t.po);
			e.commit ("MCP: Spur löschen");
			return json {{"deleted", before}};
		}
		if (args.contains ("name"))
			e.setName (t.po, s.context (nullptr), args["name"].get<std::string> ());
		e.commit ("MCP: Spur ändern");
		return json {{"id", idOf ("trk_", t.po)}, {"name", Session::name (t.po)}, {"was", before}};
	});
}

json editTime (const json& args, const TimeMap& tm)
{
	return run ([&] {
		Session s;
		std::string action = args.value ("action", "");
		double from = tm.parsePosition (args.value ("from", json ()));
		double to = tm.parsePosition (args.value ("to", json ()));
		if (to <= from)
			throw std::runtime_error ("'to' must be after 'from'");
		Edit e (s);
		if (action == "insert")
			e.insertTime (from, to), e.commit ("MCP: Zeit einfügen");
		else if (action == "delete")
			e.deleteTime (from, to, true), e.commit ("MCP: Zeit löschen");
		else if (action == "clear")
			e.deleteTime (from, to, false), e.commit ("MCP: Bereich leeren");
		else
			throw std::runtime_error ("action must be insert, delete or clear");
		return json {{"action", action}, {"from", tm.format (from)}, {"to", tm.format (to)}};
	});
}

//------------------------------------------------------------------------
// Controller events (CC, pitch bend, aftertouch, poly pressure, program change)
//------------------------------------------------------------------------
namespace {

struct CtlData
{
	Ev type = Ev::CC;
	int controller = 0; // CC number, or pitch for poly pressure
	int value = 0;      // CC 0..127, pitch bend -8192..8191, aftertouch/poly 0..127, program 0..127
	int channel = 0;
	double start = 0;   // seconds
};

const char* evName (Ev t)
{
	switch (t)
	{
		case Ev::CC: return "cc";
		case Ev::PitchBend: return "pitchbend";
		case Ev::Aftertouch: return "aftertouch";
		case Ev::PolyPressure: return "poly_pressure";
		case Ev::Program: return "program";
		default: return "other";
	}
}

Ev evFromName (const std::string& n)
{
	if (n == "cc") return Ev::CC;
	if (n == "pitchbend") return Ev::PitchBend;
	if (n == "aftertouch") return Ev::Aftertouch;
	if (n == "poly_pressure") return Ev::PolyPressure;
	if (n == "program") return Ev::Program;
	throw std::runtime_error ("controller type must be cc, pitchbend, aftertouch, poly_pressure or program");
}

bool isController (Ev t) { return t == Ev::CC || t == Ev::PitchBend || t == Ev::Aftertouch || t == Ev::PolyPressure || t == Ev::Program; }

// IMidiEvent data bytes: slot 6/7 = data1, slot 8/9 = data2 (verified per type via the ICurvePoint value)
CtlData readCtl (FUnknown* po, FUnknown* ctx)
{
	CtlData d;
	d.type = evType (po);
	auto me = qiNoRef (po, kMidiEventIID);
	if (!me)
		throw std::runtime_error ("internal: event without MIDI event interface");
	int d1 = vcall<uint16> (me, Slot::Pitch, ctx) & 0x7F;
	int d2 = vcall<int32> (me, Slot::Velocity, ctx) & 0x7F;
	d.channel = vcall<uint8> (me, Slot::Channel, ctx) & 0x0F;
	switch (d.type)
	{
		case Ev::CC: d.controller = d1, d.value = d2; break;
		case Ev::PitchBend: d.value = ((d2 << 7) | d1) - 8192; break;
		case Ev::Aftertouch: d.value = d2; break;
		case Ev::PolyPressure: d.controller = d1, d.value = d2; break;
		case Ev::Program: d.value = d1; break;
		default: break;
	}
	d.start = Session::start (po, ctx);
	return d;
}

FUnknown* makeCtl (Session& s, FUnknown* partCtx, const CtlData& d)
{
	const TUID* cid = nullptr;
	int d1 = 0, d2 = 0;
	switch (d.type)
	{
		case Ev::CC: cid = &kMidiControllerCID, d1 = d.controller, d2 = std::clamp (d.value, 0, 127); break;
		case Ev::PitchBend:
		{
			int v = std::clamp (d.value, -8192, 8191) + 8192;
			cid = &kMidiPitchBendCID, d1 = v & 0x7F, d2 = v >> 7;
			break;
		}
		case Ev::Aftertouch: cid = &kMidiAfterTouchCID, d2 = std::clamp (d.value, 0, 127); break;
		case Ev::PolyPressure: cid = &kMidiPolyPressureCID, d1 = d.controller, d2 = std::clamp (d.value, 0, 127); break;
		case Ev::Program: cid = &kMidiProgramCID, d1 = std::clamp (d.value, 0, 127); break;
		default: throw std::runtime_error ("internal: not a controller type");
	}
	FUnknown* me = s.create (*cid);
	vcall<int32> (me, Slot::SetPitch, partCtx, (int32)d1, (FUnknown*)nullptr);
	vcall<int32> (me, Slot::SetVelocity, partCtx, (int32)d2, (FUnknown*)nullptr);
	if (d.channel)
		vcall<int32> (me, 5, partCtx, (int32)d.channel, (FUnknown*)nullptr);
	auto po = qiNoRef (me, kProjectObject2IID);
	vcall<int32> (po, Slot::SetStart, partCtx, d.start, (FUnknown*)nullptr);
	vcall<int32> (po, Slot::SetEnd, partCtx, d.start, (FUnknown*)nullptr);
	return me;
}

/** controller number for CC: number or common name */
int ccNumber (const json& v)
{
	if (v.is_number ())
		return std::clamp (v.get<int> (), 0, 127);
	static const std::map<std::string, int> names = {
	    {"modulation", 1}, {"mod", 1}, {"breath", 2}, {"foot", 4}, {"portamento_time", 5}, {"volume", 7}, {"balance", 8},
	    {"pan", 10}, {"expression", 11}, {"sustain", 64}, {"portamento", 65}, {"sostenuto", 66}, {"soft", 67},
	    {"resonance", 71}, {"release", 72}, {"attack", 73}, {"cutoff", 74}, {"brightness", 74}};
	std::string n = v.is_string () ? v.get<std::string> () : "";
	for (auto& c : n)
		c = (char)tolower ((unsigned char)c);
	auto it = names.find (n);
	if (it == names.end ())
		throw std::runtime_error ("unknown controller '" + n + "' (give a number 0-127 or modulation, volume, pan, expression, sustain, cutoff, ...)");
	return it->second;
}

bool ctlMatches (const CtlData& d, Ev type, int controller)
{
	return d.type == type && ((type != Ev::CC && type != Ev::PolyPressure) || controller < 0 || d.controller == controller);
}

} // namespace

json getControllers (const json& args, const TimeMap& tm)
{
	return run ([&] {
		Session s;
		Node& t = s.track (args.value ("track", json ()));
		double from = args.contains ("from") ? tm.parsePosition (args["from"]) : -1e18;
		double to = args.contains ("to") ? tm.parsePosition (args["to"]) : 1e18;
		double anchor = args.contains ("from") ? tm.secondsToBeats (from) : 0.0;
		bool filterType = args.contains ("type");
		Ev type = filterType ? evFromName (args["type"].get<std::string> ()) : Ev::Other;
		int controller = args.contains ("controller") ? ccNumber (args["controller"]) : -1;
		std::vector<std::pair<CtlData, json>> rows;
		std::map<std::string, int> lanes;
		for (auto p : midiParts (t))
		{
			auto pctx = s.context (p->po);
			for (auto c : Session::children (p->po))
			{
				if (!isController (evType (c)))
					continue;
				auto d = readCtl (c, pctx);
				if (d.start < from || d.start >= to)
					continue;
				if (filterType && !ctlMatches (d, type, controller))
					continue;
				json j = {{"id", idOf ("ctl_", c)},
				          {"type", evName (d.type)},
				          {"pos", tm.format (d.start)},
				          {"start", std::round ((tm.secondsToBeats (d.start) - anchor) * 1000.0) / 1000.0},
				          {"value", d.value},
				          {"channel", d.channel + 1}};
				std::string lane = evName (d.type);
				if (d.type == Ev::CC || d.type == Ev::PolyPressure)
				{
					j["controller"] = d.controller;
					lane += " " + std::to_string (d.controller);
				}
				lanes[lane]++;
				rows.push_back ({d, j});
			}
		}
		std::sort (rows.begin (), rows.end (), [] (auto& a, auto& b) { return a.first.start < b.first.start; });
		json events = json::array ();
		for (auto& r : rows)
			events.push_back (r.second);
		return json {{"track", Session::name (t.po)},
		             {"anchor", args.contains ("from") ? tm.format (from) : "1.1.1.0"},
		             {"lanes", lanes},
		             {"count", events.size ()},
		             {"events", events}};
	});
}

json writeControllers (const json& args, const TimeMap& tm)
{
	return run ([&] {
		Session s;
		Node& t = s.track (args.value ("track", json ()));
		requireMidiTrack (t);
		double startS = tm.parsePosition (args.value ("start", json (1)));
		double startB = tm.secondsToBeats (startS);
		std::string mode = args.value ("mode", "add");
		if (mode != "add" && mode != "replace")
			throw std::runtime_error ("mode must be 'add' or 'replace'");

		std::vector<CtlData> out;
		std::vector<std::pair<Ev, int>> lanes; // what replace clears
		auto lane = [&] (Ev type, int ctl) {
			for (auto& l : lanes)
				if (l.first == type && l.second == ctl)
					return;
			lanes.push_back ({type, ctl});
		};
		auto parseOne = [&] (const json& e, CtlData& d) {
			d.type = evFromName (e.value ("type", "cc"));
			if (d.type == Ev::CC)
				d.controller = ccNumber (e.value ("controller", json ()));
			else if (d.type == Ev::PolyPressure)
				d.controller = parsePitch (e.value ("pitch", json ()));
			d.channel = std::clamp ((int)num (e.value ("channel", json (1)), 1) - 1, 0, 15);
		};
		double maxB = startB;
		for (auto& e : args.value ("events", json::array ()))
		{
			CtlData d;
			parseOne (e, d);
			d.value = (int)std::lround (num (e.value ("value", json ()), 0));
			double b = e.contains ("pos") ? tm.secondsToBeats (tm.parsePosition (e["pos"])) : startB + num (e.value ("start", json (0)), 0);
			d.start = tm.beatsToSeconds (b);
			maxB = std::max (maxB, b);
			lane (d.type, d.controller);
			out.push_back (d);
		}
		for (auto& r : args.value ("ramps", json::array ()))
		{
			CtlData proto;
			parseOne (r, proto);
			double b0 = r.contains ("pos") ? tm.secondsToBeats (tm.parsePosition (r["pos"])) : startB + num (r.value ("start", json (0)), 0);
			double len = num (r.value ("length", json (4)), 4);
			double step = num (r.value ("resolution", json (0.25)), 0.25);
			double v0 = num (r.value ("from_value", json ()), 0), v1 = num (r.value ("to_value", json ()), 0);
			std::string curve = r.value ("curve", "linear");
			if (len <= 0 || step <= 0)
				throw std::runtime_error ("ramp length and resolution must be > 0 beats");
			int n = (int)std::ceil (len / step - 1e-9);
			if (n > 4096)
				throw std::runtime_error ("ramp has too many points; use a coarser resolution");
			int last = INT32_MIN;
			for (int i = 0; i <= n; ++i)
			{
				double x = std::min (1.0, i * step / len);
				double y = curve == "exponential" ? x * x : curve == "logarithmic" ? std::sqrt (x) : curve == "sine" ? 0.5 - 0.5 * std::cos (M_PI * x) : x;
				CtlData d = proto;
				d.value = (int)std::lround (v0 + (v1 - v0) * y);
				if (d.value == last && i != n)
					continue; // skip repeated values
				last = d.value;
				d.start = tm.beatsToSeconds (b0 + std::min (len, i * step));
				out.push_back (d);
			}
			maxB = std::max (maxB, b0 + len);
			lane (proto.type, proto.controller);
		}
		for (auto& c : args.value ("clear", json::array ()))
		{
			Ev type = evFromName (c.value ("type", "cc"));
			int ctl = -1;
			if (type == Ev::CC && c.contains ("controller"))
				ctl = ccNumber (c["controller"]);
			lane (type, ctl);
		}
		if (out.empty () && mode != "replace")
			throw std::runtime_error ("nothing to write: give events or ramps (or mode replace with clear)");

		double rangeEndB = args.contains ("length") ? startB + num (args["length"], 0) : std::max (maxB + 1e-6, startB + 1e-6);
		if (mode == "replace" && !args.contains ("length") && out.empty ())
			throw std::runtime_error ("give 'length' for the range to clear");
		double rangeEndS = tm.beatsToSeconds (rangeEndB);
		auto tctx = s.context (t.po);
		bool created = false;
		FUnknown* part = nullptr;
		if (out.empty ())
		{ // only clearing: use the parts that overlap
			for (auto p : midiParts (t))
				if (Session::start (p->po, tctx) < rangeEndS && Session::end (p->po, tctx) > startS)
				{
					part = p->po;
					break;
				}
			if (!part)
				return json {{"track", Session::name (t.po)}, {"added", 0}, {"removed", 0}};
		}
		else
			part = targetPart (s, t, startS, std::max (rangeEndB, maxB + 1e-3), tm, created);
		auto pctx = s.context (part);
		Edit e (s);
		double needEndB = std::max (rangeEndB, maxB + 1e-3);
		if (!out.empty () && Session::end (part, tctx) < tm.beatsToSeconds (needEndB) - 1e-9)
			e.setEnd (part, tctx, tm.beatsToSeconds (tm.barStartBeats (needEndB - 1e-6) + tm.barLengthBeats (needEndB - 1e-6)));
		int removed = 0;
		if (mode == "replace")
			for (auto p : midiParts (t))
			{
				auto ctx2 = s.context (p->po);
				for (auto c : Session::children (p->po))
				{
					if (!isController (evType (c)))
						continue;
					auto d = readCtl (c, ctx2);
					if (d.start < startS - 1e-9 || d.start >= rangeEndS - 1e-9)
						continue;
					for (auto& l : lanes)
						if (ctlMatches (d, l.first, l.second))
						{
							e.remove (ctx2, c);
							++removed;
							break;
						}
				}
			}
		for (auto& d : out)
			e.insert (pctx, makeCtl (s, pctx, d));
		e.commit (mode == "replace" ? "MCP: Controller ersetzen" : "MCP: Controller schreiben");
		return json {{"track", Session::name (t.po)},
		             {"part_id", idOf ("prt_", part)},
		             {"part_created", created},
		             {"range", {tm.format (startS), tm.format (rangeEndS)}},
		             {"added", out.size ()},
		             {"removed", removed}};
	});
}

//------------------------------------------------------------------------
// Timing: quantize and humanize
//------------------------------------------------------------------------
namespace {

/** grid in beats: "1/16", "1/8T" (triplet), "1/8." (dotted), or a number of beats */
double parseGrid (const json& g)
{
	if (g.is_number ())
	{
		double v = g.get<double> ();
		if (v <= 0)
			throw std::runtime_error ("grid must be > 0 beats");
		return v;
	}
	std::string s = g.is_string () ? g.get<std::string> () : "1/16";
	double mult = 1;
	if (!s.empty () && (s.back () == 'T' || s.back () == 't'))
		mult = 2.0 / 3.0, s.pop_back ();
	else if (!s.empty () && s.back () == '.')
		mult = 1.5, s.pop_back ();
	auto slash = s.find ('/');
	if (slash == std::string::npos)
		throw std::runtime_error ("grid like \"1/16\", \"1/8T\", \"1/8.\" or a number of beats");
	double den = atof (s.c_str () + slash + 1), numr = atof (s.substr (0, slash).c_str ());
	if (den <= 0 || numr <= 0)
		throw std::runtime_error ("bad grid '" + g.dump () + "'");
	return 4.0 * numr / den * mult;
}

/** deterministic pseudo-random numbers in [-1, 1] with a bell-shaped distribution */
struct Rng
{
	uint64_t x;
	explicit Rng (uint64_t seed) : x (seed * 0x9E3779B97F4A7C15ull + 1) {}
	double uni ()
	{
		x ^= x << 13, x ^= x >> 7, x ^= x << 17;
		return (x >> 11) * (1.0 / 9007199254740992.0);
	}
	double bell () { return (uni () + uni () + uni () - 1.5) / 1.5; }
};

struct NoteRef
{
	FUnknown* note;
	FUnknown* part;
	NoteData d;
};

std::vector<NoteRef> notesInRange (Session& s, Node& t, const json& args, const TimeMap& tm)
{
	double from = args.contains ("from") ? tm.parsePosition (args["from"]) : -1e18;
	double to = args.contains ("to") ? tm.parsePosition (args["to"]) : 1e18;
	std::set<int> pitches;
	for (auto& p : args.value ("pitches", json::array ()))
		pitches.insert (parsePitch (p));
	std::vector<NoteRef> v;
	for (auto p : midiParts (t))
	{
		auto pctx = s.context (p->po);
		for (auto n : notesOf (p->po))
		{
			auto d = readNote (n, pctx);
			if (d.start >= from - 1e-9 && d.start < to - 1e-9 && (pitches.empty () || pitches.count (d.pitch)))
				v.push_back ({n, p->po, d});
		}
	}
	return v;
}

/** replaces notes whose data changed; one undo step */
json applyNoteChanges (Session& s, std::vector<NoteRef>& notes, const std::vector<NoteData>& changed, const char* label)
{
	Edit e (s);
	int moved = 0;
	for (size_t i = 0; i < notes.size (); ++i)
	{
		auto& a = notes[i].d;
		auto& b = changed[i];
		if (std::fabs (a.start - b.start) < 1e-7 && std::fabs (a.end - b.end) < 1e-7 && a.velocity == b.velocity)
			continue;
		auto pctx = s.context (notes[i].part);
		if (std::fabs (a.start - b.start) < 1e-7 && std::fabs (a.end - b.end) < 1e-7)
			e.setVelocity (qiNoRef (notes[i].note, kMidiEventIID), pctx, b.velocity);
		else
		{
			e.remove (pctx, notes[i].note);
			e.insert (pctx, makeNote (s, pctx, b));
		}
		++moved;
	}
	e.commit (label);
	return json {{"notes", notes.size ()}, {"changed", moved}, {"note_ids_changed", moved > 0}};
}

} // namespace

json quantizeNotes (const json& args, const TimeMap& tm)
{
	return run ([&] {
		Session s;
		Node& t = s.track (args.value ("track", json ()));
		requireMidiTrack (t);
		double grid = parseGrid (args.value ("grid", json ("1/16")));
		double strength = std::clamp (num (args.value ("strength", json (1)), 1), 0.0, 1.0);
		double swing = std::clamp (num (args.value ("swing", json (0)), 0), 0.0, 1.0);
		bool ends = args.value ("ends", false);
		auto notes = notesInRange (s, t, args, tm);
		std::vector<NoteData> out;
		for (auto& n : notes)
		{
			NoteData d = n.d;
			double sb = tm.secondsToBeats (d.start), eb = tm.secondsToBeats (d.end);
			double bar = tm.barStartBeats (sb + 1e-9);
			double k = std::round ((sb - bar) / grid);
			double target = bar + k * grid;
			if (swing > 0 && ((long long)k & 1))
				target += swing * grid / 3.0; // 100 % = triplet feel
			double ns = sb + strength * (target - sb);
			double ne = ns + (eb - sb);
			if (ends)
			{
				double len = std::max (grid, std::round ((eb - sb) / grid) * grid);
				ne = ns + (eb - sb) + strength * (len - (eb - sb));
			}
			d.start = tm.beatsToSeconds (ns);
			d.end = tm.beatsToSeconds (ne);
			out.push_back (d);
		}
		json r = applyNoteChanges (s, notes, out, "MCP: Quantisieren");
		r["grid_beats"] = grid;
		return r;
	});
}

json humanizeNotes (const json& args, const TimeMap& tm)
{
	return run ([&] {
		Session s;
		Node& t = s.track (args.value ("track", json ()));
		requireMidiTrack (t);
		double timingMs = std::max (0.0, num (args.value ("timing_ms", json (10)), 10));
		double velAmt = std::max (0.0, num (args.value ("velocity", json (8)), 8));
		double lenPct = std::clamp (num (args.value ("length_pct", json (0)), 0), 0.0, 50.0);
		Rng rng ((uint64_t)num (args.value ("seed", json (1)), 1));
		auto notes = notesInRange (s, t, args, tm);
		std::vector<NoteData> out;
		for (auto& n : notes)
		{
			NoteData d = n.d;
			double len = d.end - d.start;
			double dt = rng.bell () * timingMs / 1000.0;
			d.start = std::max (0.0, d.start + dt);
			len *= 1.0 + rng.bell () * lenPct / 100.0;
			d.end = d.start + std::max (0.005, len);
			d.velocity = std::clamp ((int)std::lround (d.velocity + rng.bell () * velAmt), 1, 127);
			out.push_back (d);
		}
		(void)tm;
		return applyNoteChanges (s, notes, out, "MCP: Humanisieren");
	});
}

//------------------------------------------------------------------------
// Mixer: a track's channel strip (volume, pan, mute, solo)
//------------------------------------------------------------------------
namespace {

namespace MixSlot {
// ITrack
constexpr int Channel = 7;
// IController
constexpr int Lookup = 4; // (const char* name) -> Binding::Value* (owned by the channel)
// Binding::Value (primary vtable)
constexpr int SetValue = 29, GetValue = 30, GetNormalized = 36, SetNormalized = 37;
// Binding::Value edit protocol, as a UI control drives it
constexpr int PerformEdit = 50, BeginEdit = 51, EndEdit = 52;
// VSTVolumeValue
constexpr int GetGain = 116, SetGain = 118;
} // namespace MixSlot

/** Set a Binding value the way a UI control does: beginEdit, set, performEdit, endEdit.
 *  The setters alone only change the model; performEdit is what hands the value to its
 *  owner (audio engine, plug-in, automation state). Without it a mute lights the button
 *  but stays inaudible. */
template <typename T>
void editValue (void* v, int setSlot, T value)
{
	vcall<void> (v, MixSlot::BeginEdit);
	vcall<void> (v, setSlot, value);
	vcall<void> (v, MixSlot::PerformEdit);
	vcall<void> (v, MixSlot::EndEdit, (int32)0);
}

struct Strip
{
	void* volume = nullptr; // VSTVolumeValue
	void* pan = nullptr;    // VstParamValue, normalized 0..1 (0.5 = centre)
	void* mute = nullptr;
	void* solo = nullptr;
};

/** Channel strip values of a track, or false when the track has no audio channel (MIDI, folder, marker ...). */
/** IController of a track's VST mixer channel (audio, instrument, group), or nullptr. */
void* channelController (Node& t)
{
	if (t.kind != Kind::Track)
		return nullptr;
	void* itrack = Introspect::subobject (t.po, "Steinberg::ITrack");
	if (!itrack)
		return nullptr;
	void* ch = vcall<void*> (itrack, MixSlot::Channel);
	if (!ch)
		return nullptr;
	std::string cls = Introspect::className (ch);
	for (auto& c : cls)
		c = (char)tolower ((unsigned char)c);
	if (cls.find ("vst") == std::string::npos || cls.find ("channel") == std::string::npos)
		return nullptr; // only VST audio/instrument/group channels have these values
	return Introspect::subobject (ch, "Steinberg::IController");
}

void* lookupValue (void* ctl, const std::string& name, const char* wantCls)
{
	void* v = vcall<void*> (ctl, MixSlot::Lookup, name.c_str ());
	if (v && wantCls && Introspect::className (v).find (wantCls) == std::string::npos)
		return nullptr;
	return v;
}

bool stripOf (Node& t, Strip& out)
{
	void* ctl = channelController (t);
	if (!ctl)
		return false;
	auto look = [&] (const char* n, const char* wantCls) -> void* {
		void* v = vcall<void*> (ctl, MixSlot::Lookup, n);
		if (v && wantCls && Introspect::className (v).find (wantCls) == std::string::npos)
			return nullptr;
		return v;
	};
	out.volume = look ("volume", "VSTVolumeValue");
	out.pan = look ("panner/PanPosCenterX", "VstParamValue");
	out.mute = look ("mute", nullptr);
	out.solo = look ("solo", nullptr);
	return out.volume != nullptr;
}

double gainToDb (double g) { return g <= 1e-6 ? -INFINITY : 20.0 * std::log10 (g); }
double round1 (double v) { return std::round (v * 10.0) / 10.0; }

json stripJson (Node& t, const Strip& st)
{
	json j = {{"track", Session::name (t.po)}, {"id", idOf ("trk_", t.po)}};
	double db = gainToDb (vcall<float> (st.volume, MixSlot::GetGain));
	j["volume_db"] = std::isfinite (db) ? json (round1 (db)) : json ("-inf");
	if (st.pan)
		j["pan"] = std::round ((vcall<float> (st.pan, MixSlot::GetNormalized) - 0.5) * 200.0);
	if (st.mute)
		j["mute"] = vcall<int32> (st.mute, MixSlot::GetValue) != 0;
	if (st.solo)
		j["solo"] = vcall<int32> (st.solo, MixSlot::GetValue) != 0;
	return j;
}

} // namespace

json getMixer (const json& args)
{
	return run ([&] {
		Session s;
		std::vector<Node*> sel;
		if (args.contains ("track"))
			sel.push_back (&s.track (args["track"]));
		else
			sel = s.tracks ();
		json channels = json::array ();
		json without = json::array ();
		for (auto t : sel)
		{
			Strip st;
			if (stripOf (*t, st))
				channels.push_back (stripJson (*t, st));
			else if (t->kind == Kind::Track)
				without.push_back (Session::name (t->po));
		}
		json out = {{"channels", channels}};
		if (!without.empty ())
			out["no_audio_channel"] = without;
		return out;
	});
}

json setMixer (const json& args)
{
	return run ([&] {
		Session s;
		Node& t = s.track (args.value ("track", json ()));
		Strip st;
		if (!stripOf (t, st))
			throw std::runtime_error ("track '" + Session::name (t.po) + "' has no audio mixer channel (MIDI tracks: use write_controllers with volume/pan)");
		if (args.contains ("volume_db"))
		{
			const json& v = args["volume_db"];
			double db = v.is_string () ? -INFINITY : v.get<double> ();
			if (db > 6.0)
				throw std::runtime_error ("volume_db: at most +6 dB");
			float gain = (!std::isfinite (db) || db <= -120.0) ? 0.0f : (float)std::pow (10.0, db / 20.0);
			editValue (st.volume, MixSlot::SetGain, gain);
		}
		if (args.contains ("pan"))
		{
			if (!st.pan)
				throw std::runtime_error ("this channel has no stereo panner");
			double p = std::clamp (args["pan"].get<double> (), -100.0, 100.0);
			editValue (st.pan, MixSlot::SetNormalized, (float)(0.5 + p / 200.0));
		}
		if (args.contains ("mute") && st.mute)
			editValue (st.mute, MixSlot::SetValue, (int32)(args["mute"].get<bool> () ? 1 : 0));
		if (args.contains ("solo") && st.solo)
			editValue (st.solo, MixSlot::SetValue, (int32)(args["solo"].get<bool> () ? 1 : 0));
		return stripJson (t, st);
	});
}

//------------------------------------------------------------------------
// Insert effects and their parameters
//------------------------------------------------------------------------
namespace {

namespace FxSlot {
// IValue2 (subobject of Binding values)
constexpr int GetString = 3, SetInt = 6, FromString = 18;
// VstEffectTypeValue (primary vtable)
constexpr int PopulateMenu = 106, UpdateRange = 111;
// IOptionMenu
constexpr int Menu = 5;
// IMenu / IMenuItem
constexpr int ItemAt = 9, Title = 4;
// UCommandMenuItem (primary): the item's value tag
constexpr int Tag = 34;
constexpr int MaxInsertSlots = 16;
} // namespace FxSlot

void* iface (void* obj, const char* base)
{
	void* p = Introspect::subobject (obj, base);
	if (!p)
		throw std::runtime_error (std::string ("internal: ") + base + " not found");
	return p;
}

std::string valueString (void* value)
{
	char16_t buf[130] = {0};
	vcall<void> (iface (value, "Steinberg::IValue2"), FxSlot::GetString, buf);
	buf[128] = 0;
	return utf8 (buf);
}

std::string readU16 (const char16_t* p, size_t maxLen = 256)
{
	char16_t buf[257] = {0};
	for (size_t i = 0; p && i < maxLen; ++i)
	{
		if (!Introspect::readSafe (p + i, &buf[i], sizeof (char16_t)) || !buf[i])
			break;
	}
	return utf8 (buf);
}

void* effectType (void* ctl, int slot)
{
	return lookupValue (ctl, "inserts:slot" + std::to_string (slot) + ":effectType", "VstEffectTypeValue");
}

struct MenuEntry { std::string path, name; int tag; };

/** Effects offered by an insert slot's menu (exactly what the UI offers there: no instruments). */
std::vector<MenuEntry> menuEntries (void* typeValue)
{
	vcall<int64> (typeValue, FxSlot::PopulateMenu);
	vcall<void> (typeValue, FxSlot::UpdateRange);
	void* menu = vcall<void*> (iface (typeValue, "Steinberg::IOptionMenu"), FxSlot::Menu);
	std::vector<MenuEntry> out;
	std::function<void (void*, const std::string&, int)> walk = [&] (void* m, const std::string& path, int depth) {
		for (int i = 0; i < 2000 && m; ++i)
		{
			void* item = vcall<void*> (m, FxSlot::ItemAt, (int32)i);
			if (!item)
				break;
			std::string title = readU16 (vcall<const char16_t*> (item, FxSlot::Title));
			title.erase (0, title.find_first_not_of (' '));
			std::string cls = Introspect::className (item);
			void* top = Introspect::subobject (item, cls);
			if (cls.size () >= 5 && cls.compare (cls.size () - 5, 5, "UMenu") == 0)
			{
				if (depth < 4)
					walk (Introspect::subobject (top, "Steinberg::IMenu"), path + title + "/", depth + 1);
			}
			else if (cls.find ("CommandMenuItem") != std::string::npos && !title.empty () && title != "~-~" && top)
			{
				int tag = vcall<int32> (top, FxSlot::Tag);
				if (tag > 0)
					out.push_back ({path + title, title, tag});
			}
		}
	};
	walk (menu, "", 0);
	return out;
}

std::string lower (std::string x)
{
	for (auto& c : x)
		c = (char)tolower ((unsigned char)c);
	return x;
}

void* insertController (Session& s, const json& args, Node** trackOut = nullptr)
{
	Node& t = s.track (args.value ("track", json ()));
	void* ctl = channelController (t);
	if (!ctl)
		throw std::runtime_error ("track '" + Session::name (t.po) + "' has no audio channel (inserts need an audio, instrument or group track)");
	if (trackOut)
		*trackOut = &t;
	return ctl;
}

int slotArg (const json& args)
{
	int slot = args.value ("slot", 0);
	if (slot < 1 || slot > FxSlot::MaxInsertSlots)
		throw std::runtime_error ("slot: 1.." + std::to_string (FxSlot::MaxInsertSlots));
	return slot;
}

json insertsJson (void* ctl)
{
	json slots = json::array ();
	for (int n = 1; n <= FxSlot::MaxInsertSlots; ++n)
	{
		void* et = effectType (ctl, n);
		if (!et)
			break;
		if (vcall<int32> (et, MixSlot::GetValue) <= 0)
			continue;
		json j = {{"slot", n}, {"plugin", valueString (et)}};
		if (void* b = lookupValue (ctl, "inserts:slot" + std::to_string (n) + ":bypass", nullptr))
			j["bypass"] = vcall<int32> (b, MixSlot::GetValue) != 0;
		slots.push_back (j);
	}
	return slots;
}

/** title and units of a VstParamValue (Steinberg::String members, see docs/internals.md) */
std::string paramString (void* v, size_t off)
{
	const char16_t* p = nullptr;
	uint32_t len = 0;
	if (!Introspect::readSafe ((char*)v + off, &p, sizeof (p)) || !Introspect::readSafe ((char*)v + off + 8, &len, sizeof (len)))
		return {};
	len &= 0x3fffffff;
	return (p && len < 256) ? readU16 (p, len) : std::string ();
}

struct Param { int index; void* value; std::string title, units; };

std::vector<Param> paramsOf (void* ctl, int slot)
{
	std::vector<Param> out;
	for (int i = 0; i < 4096; ++i)
	{
		void* v = lookupValue (ctl, "inserts:slot" + std::to_string (slot) + ":param:" + std::to_string (i), nullptr);
		if (!v)
			break;
		if (Introspect::className (v) != "Steinberg::VstParamValue")
			continue;
		out.push_back ({i, v, paramString (v, 0x90), paramString (v, 0xa8)});
	}
	return out;
}

json paramJson (const Param& p)
{
	json j = {{"index", p.index}, {"name", p.title}, {"value", valueString (p.value)},
	          {"normalized", std::round (vcall<float> (p.value, MixSlot::GetNormalized) * 10000.0) / 10000.0}};
	if (!p.units.empty ())
		j["units"] = p.units;
	return j;
}

} // namespace

json listPlugins (const json& args)
{
	return run ([&] {
		Session s;
		bool instruments = args.value ("kind", "effect") == "instrument";
		auto typeOf = [&] (void* c) { return instruments ? lookupValue (c, "effectType", "VstEffectTypeValue") : effectType (c, 1); };
		void* et = nullptr;
		if (args.contains ("track"))
			et = typeOf (insertController (s, args));
		else
			for (auto t : s.tracks ())
				if (void* c = channelController (*t))
					if ((et = typeOf (c)))
						break;
		if (!et)
			throw std::runtime_error (instruments ? "needs an instrument track to read the instrument list (add_track type instrument)"
			                                      : "needs a track with an audio channel to read the effect list (add an audio track first)");
		std::string filter = lower (args.value ("filter", ""));
		json list = json::array ();
		std::set<std::string> seen;
		for (auto& e : menuEntries (et))
			if ((filter.empty () || lower (e.path).find (filter) != std::string::npos) && seen.insert (e.path).second)
				list.push_back (e.path);
		return json {{"count", list.size ()}, {instruments ? "instruments" : "effects", list}};
	});
}

json getInserts (const json& args)
{
	return run ([&] {
		Session s;
		Node* t = nullptr;
		void* ctl = insertController (s, args, &t);
		json out = {{"track", Session::name (t->po)}, {"inserts", insertsJson (ctl)}};
		if (void* inst = lookupValue (ctl, "effectType", "VstEffectTypeValue"))
			out["instrument"] = vcall<int32> (inst, MixSlot::GetValue) > 0 ? json (valueString (inst)) : json (nullptr);
		return out;
	});
}

json setInstrument (const json& args)
{
	return run ([&] {
		Session s;
		Node* t = nullptr;
		void* ctl = insertController (s, args, &t);
		void* et = lookupValue (ctl, "effectType", "VstEffectTypeValue");
		if (!et || t->type != "instrument")
			throw std::runtime_error ("track '" + Session::name (t->po) + "' is not an instrument track");
		int value = 0;
		if (args.contains ("plugin") && !args["plugin"].is_null () && args["plugin"] != "")
		{
			std::string want = lower (args["plugin"].get<std::string> ());
			std::set<int> tags;
			for (auto& e : menuEntries (et))
				if (lower (e.path) == want || lower (e.name) == want)
					tags.insert (e.tag);
			if (tags.empty ())
				throw std::runtime_error ("no instrument '" + args["plugin"].get<std::string> () + "' (see list_plugins kind instrument)");
			if (tags.size () > 1)
				throw std::runtime_error ("'" + args["plugin"].get<std::string> () + "' is ambiguous; use \"Category/Name\"");
			value = *tags.begin ();
		}
		else
			vcall<void> (et, FxSlot::UpdateRange);
		vcall<void> (iface (et, "Steinberg::IValue2"), FxSlot::SetInt, (int32)value);
		if (vcall<int32> (et, MixSlot::GetValue) != value)
			throw std::runtime_error ("Cubase did not accept the instrument");
		return json {{"track", Session::name (t->po)}, {"instrument", value ? json (valueString (et)) : json (nullptr)}};
	});
}

json setInsert (const json& args)
{
	return run ([&] {
		Session s;
		Node* t = nullptr;
		void* ctl = insertController (s, args, &t);
		int slot = slotArg (args);
		void* et = effectType (ctl, slot);
		if (!et)
			throw std::runtime_error ("this channel has no insert slot " + std::to_string (slot));
		if (args.contains ("plugin"))
		{
			int value = 0;
			if (!args["plugin"].is_null () && args["plugin"] != "")
			{
				std::string want = lower (args["plugin"].get<std::string> ());
				std::vector<MenuEntry> hits;
				for (auto& e : menuEntries (et))
					if (lower (e.path) == want || lower (e.name) == want)
						hits.push_back (e);
				if (hits.empty ())
					throw std::runtime_error ("no effect '" + args["plugin"].get<std::string> () + "' (see list_plugins; instruments cannot be inserts)");
				std::set<int> tags;
				for (auto& h : hits)
					tags.insert (h.tag);
				if (tags.size () > 1)
				{
					std::string paths;
					for (auto& h : hits)
						paths += (paths.empty () ? "" : ", ") + h.path;
					throw std::runtime_error ("'" + args["plugin"].get<std::string> () + "' is ambiguous: " + paths);
				}
				value = hits[0].tag;
			}
			else
				vcall<void> (et, FxSlot::UpdateRange);
			vcall<void> (iface (et, "Steinberg::IValue2"), FxSlot::SetInt, (int32)value);
			if (vcall<int32> (et, MixSlot::GetValue) != value)
				throw std::runtime_error ("Cubase did not accept the plug-in for this slot");
		}
		if (args.contains ("bypass"))
		{
			void* b = lookupValue (ctl, "inserts:slot" + std::to_string (slot) + ":bypass", nullptr);
			if (!b)
				throw std::runtime_error ("slot has no bypass switch");
			editValue (b, MixSlot::SetValue, (int32)(args["bypass"].get<bool> () ? 1 : 0));
		}
		return json {{"track", Session::name (t->po)}, {"inserts", insertsJson (ctl)}};
	});
}

json getPluginParams (const json& args)
{
	return run ([&] {
		Session s;
		void* ctl = insertController (s, args);
		int slot = slotArg (args);
		void* et = effectType (ctl, slot);
		if (!et || vcall<int32> (et, MixSlot::GetValue) <= 0)
			throw std::runtime_error ("insert slot " + std::to_string (slot) + " is empty");
		std::string filter = lower (args.value ("filter", ""));
		json list = json::array ();
		for (auto& p : paramsOf (ctl, slot))
			if (filter.empty () || lower (p.title).find (filter) != std::string::npos)
				list.push_back (paramJson (p));
		return json {{"plugin", valueString (et)}, {"slot", slot}, {"params", list}};
	});
}

json setPluginParams (const json& args)
{
	return run ([&] {
		Session s;
		void* ctl = insertController (s, args);
		int slot = slotArg (args);
		void* et = effectType (ctl, slot);
		if (!et || vcall<int32> (et, MixSlot::GetValue) <= 0)
			throw std::runtime_error ("insert slot " + std::to_string (slot) + " is empty");
		auto params = paramsOf (ctl, slot);
		json changed = json::array ();
		for (auto& c : args.value ("params", json::array ()))
		{
			const Param* p = nullptr;
			if (c.contains ("index"))
			{
				int i = c["index"].get<int> ();
				for (auto& x : params)
					if (x.index == i)
						p = &x;
			}
			else
			{
				std::string n = lower (c.value ("name", ""));
				for (auto& x : params)
					if (lower (x.title) == n)
					{
						if (p)
							throw std::runtime_error ("parameter name '" + c.value ("name", "") + "' is ambiguous; use index");
						p = &x;
					}
			}
			if (!p)
				throw std::runtime_error ("no parameter " + c.dump () + " (see get_plugin_params)");
			if (c.contains ("normalized"))
				editValue (p->value, MixSlot::SetNormalized, (float)std::clamp (c["normalized"].get<double> (), 0.0, 1.0));
			else if (c.contains ("value"))
			{
				std::string v = c["value"].is_string () ? c["value"].get<std::string> () : c["value"].dump ();
				std::string lv = lower (v);
				float target;
				if (c["value"].is_boolean () || lv == "on" || lv == "off")
					target = (c["value"].is_boolean () ? c["value"].get<bool> () : lv == "on") ? 1.0f : 0.0f;
				else
				{
					// Let the parameter parse the text (units, scaling), then apply the resulting
					// normalized value through the edit protocol: fromString alone only changes the
					// model and the plug-in never hears about it.
					float before = vcall<float> (p->value, MixSlot::GetNormalized);
					auto u = utf16 (v);
					vcall<void> (iface (p->value, "Steinberg::IValue2"), FxSlot::FromString, u.c_str (), (int32)0);
					target = vcall<float> (p->value, MixSlot::GetNormalized);
					vcall<void> (p->value, MixSlot::SetNormalized, before); // restore, so the edit below is a real change
				}
				editValue (p->value, MixSlot::SetNormalized, target);
			}
			else
				throw std::runtime_error ("give 'value' (as shown, e.g. \"300 ms\", \"On\") or 'normalized' (0..1)");
			changed.push_back (paramJson (*p));
		}
		return json {{"plugin", valueString (et)}, {"slot", slot}, {"changed", changed}};
	});
}

//------------------------------------------------------------------------
// Sends
//------------------------------------------------------------------------
namespace {

constexpr int kMaxSends = 8;

std::string sendName (int slot, const char* what) { return "sends:slot" + std::to_string (slot) + ":" + what; }

json sendJson (void* ctl, int slot, void* bus)
{
	json j = {{"slot", slot}, {"destination", vcall<int32> (bus, MixSlot::GetValue) != 0 ? json (valueString (bus)) : json (nullptr)}};
	if (void* on = lookupValue (ctl, sendName (slot, "on"), nullptr))
		j["on"] = vcall<int32> (on, MixSlot::GetValue) != 0;
	if (void* vol = lookupValue (ctl, sendName (slot, "volume"), "VSTVolumeValue"))
	{
		double db = gainToDb (vcall<float> (vol, MixSlot::GetGain));
		j["volume_db"] = std::isfinite (db) ? json (round1 (db)) : json ("-inf");
	}
	if (void* pp = lookupValue (ctl, sendName (slot, "prePost"), nullptr))
		j["pre_fader"] = vcall<int32> (pp, MixSlot::GetValue) != 0;
	return j;
}

} // namespace

json getSends (const json& args)
{
	return run ([&] {
		Session s;
		Node* t = nullptr;
		void* ctl = insertController (s, args, &t);
		json list = json::array ();
		for (int n = 1; n <= kMaxSends; ++n)
		{
			void* bus = lookupValue (ctl, sendName (n, "outputBus"), "VSTBusValue");
			if (!bus)
				break;
			if (vcall<int32> (bus, MixSlot::GetValue) != 0)
				list.push_back (sendJson (ctl, n, bus));
		}
		return json {{"track", Session::name (t->po)}, {"sends", list}};
	});
}

json setSend (const json& args)
{
	return run ([&] {
		Session s;
		Node* t = nullptr;
		void* ctl = insertController (s, args, &t);
		int slot = args.value ("slot", 0);
		if (slot < 1 || slot > kMaxSends)
			throw std::runtime_error ("slot: 1.." + std::to_string (kMaxSends));
		void* bus = lookupValue (ctl, sendName (slot, "outputBus"), "VSTBusValue");
		if (!bus)
			throw std::runtime_error ("this channel has no send " + std::to_string (slot));
		if (args.contains ("destination"))
		{
			int value = 0;
			if (!args["destination"].is_null () && args["destination"] != "")
			{
				std::string want = lower (args["destination"].get<std::string> ());
				std::vector<MenuEntry> hits;
				std::string offered;
				for (auto& e : menuEntries (bus))
				{
					std::string n = lower (e.name);
					size_t dash = n.find (" - ");
					if (n == want || lower (e.path) == want || (dash != std::string::npos && n.substr (dash + 3) == want))
						hits.push_back (e);
					offered += (offered.empty () ? "" : ", ") + e.path;
				}
				if (hits.empty ())
					throw std::runtime_error ("no destination '" + args["destination"].get<std::string> () + "'; offered: " + offered);
				if (hits.size () > 1)
					throw std::runtime_error ("destination '" + args["destination"].get<std::string> () + "' is ambiguous");
				value = hits[0].tag;
			}
			vcall<void> (iface (bus, "Steinberg::IValue2"), FxSlot::SetInt, (int32)value);
			if (vcall<int32> (bus, MixSlot::GetValue) != value)
				throw std::runtime_error ("Cubase did not accept the destination");
		}
		if (args.contains ("volume_db"))
		{
			void* vol = lookupValue (ctl, sendName (slot, "volume"), "VSTVolumeValue");
			const json& v = args["volume_db"];
			double db = v.is_string () ? -INFINITY : v.get<double> ();
			if (db > 6.0)
				throw std::runtime_error ("volume_db: at most +6 dB");
			if (vol)
				editValue (vol, MixSlot::SetGain, (!std::isfinite (db) || db <= -120.0) ? 0.0f : (float)std::pow (10.0, db / 20.0));
		}
		if (args.contains ("on"))
			if (void* on = lookupValue (ctl, sendName (slot, "on"), nullptr))
				editValue (on, MixSlot::SetValue, (int32)(args["on"].get<bool> () ? 1 : 0));
		if (args.contains ("pre_fader"))
			if (void* pp = lookupValue (ctl, sendName (slot, "prePost"), nullptr))
				editValue (pp, MixSlot::SetValue, (int32)(args["pre_fader"].get<bool> () ? 1 : 0));
		return json {{"track", Session::name (t->po)}, {"send", sendJson (ctl, slot, bus)}};
	});
}

//------------------------------------------------------------------------
// Automation of volume, pan and mute
//------------------------------------------------------------------------
namespace {

const TUID kParamEventCID = INLINE_UID (0x501B33DD, 0xB7174533, 0xB793E140, 0x8425375F); // MParamEvent

namespace AutoSlot {
constexpr int Automation = 6;                 // ITrack -> IAutomation
constexpr int TrackFor = 4;                   // IAutomation: (int kind, int create) -> IAutomationTrack
constexpr int SetRead = 9, IsRead = 10;       // IAutomation
constexpr int GetValue = 7, SetValue = 8;     // ICurvePoint: normalized double
constexpr int DbToPosition = 120, PositionToDb = 121; // VSTVolumeValue (float)
} // namespace AutoSlot

struct AutoTarget
{
	Node* track = nullptr;
	void* automation = nullptr; // IAutomation
	FUnknown* lane = nullptr;   // IProjectObject2 of the MAutomationTrackEvent (nullptr: none yet)
	int kind = 0;               // 0 volume, 1 pan, 2 mute
	Strip strip;
	void* readEnable = nullptr; // channel's "readEnable" Binding value: the track's R button
};

/** Automation read state as the track's R button shows it. */
bool readState (const AutoTarget& a)
{
	if (a.readEnable)
		return vcall<int32> (a.readEnable, MixSlot::GetValue) != 0;
	return vcall<int32> (a.automation, AutoSlot::IsRead) != 0;
}

/** Switch automation read like the R button: through the channel's readEnable value with
 *  the edit protocol. Only that connects the lanes to playback; IAutomation::setRead alone
 *  sets the flag but the engine keeps ignoring the curves. */
void setReadState (const AutoTarget& a, bool on)
{
	if (a.readEnable)
		editValue (a.readEnable, MixSlot::SetValue, (int32)(on ? 1 : 0));
	else
		vcall<int32> (a.automation, AutoSlot::SetRead, (int32)(on ? 1 : 0));
}

int kindOf (const std::string& p)
{
	if (p == "volume") return 0;
	if (p == "pan") return 1;
	if (p == "mute") return 2;
	throw std::runtime_error ("param must be volume, pan or mute");
}

AutoTarget autoTarget (Session& s, const json& args, bool create)
{
	AutoTarget a;
	a.track = &s.track (args.value ("track", json ()));
	if (!stripOf (*a.track, a.strip))
		throw std::runtime_error ("track '" + Session::name (a.track->po) + "' has no audio channel (MIDI tracks: use write_controllers)");
	a.kind = kindOf (args.value ("param", "volume"));
	if (void* ctl = channelController (*a.track))
		a.readEnable = lookupValue (ctl, "readEnable", nullptr);
	void* itrack = iface (a.track->po, "Steinberg::ITrack");
	a.automation = vcall<void*> (itrack, AutoSlot::Automation);
	if (!a.automation)
		throw std::runtime_error ("internal: track has no automation");
	void* at = vcall<void*> (a.automation, AutoSlot::TrackFor, (int32)a.kind, (int32)(create ? 1 : 0));
	if (at)
		a.lane = (FUnknown*)Introspect::subobject (at, "Steinberg::IProjectObject2");
	if (create && !a.lane)
		throw std::runtime_error ("Cubase could not create the automation lane");
	return a;
}

/** normalized automation value <-> musical value */
json fromNorm (const AutoTarget& a, double n)
{
	if (a.kind == 0)
	{
		float db = vcall<float> (a.strip.volume, AutoSlot::PositionToDb, (float)n); // normalized fader position
		return db <= -254.0f ? json ("-inf") : json (std::round (db * 10.0) / 10.0);
	}
	if (a.kind == 1)
		return std::round ((n - 0.5) * 200.0);
	return n >= 0.5;
}

double toNorm (const AutoTarget& a, const json& v)
{
	if (a.kind == 0)
	{
		double db = v.is_string () ? -INFINITY : v.get<double> ();
		if (db > 6.0)
			throw std::runtime_error ("volume: at most +6 dB");
		if (!std::isfinite (db) || db <= -120.0)
			return 0.0;
		return std::clamp ((double)vcall<float> (a.strip.volume, AutoSlot::DbToPosition, (float)db), 0.0, 1.0);
	}
	if (a.kind == 1)
		return std::clamp (0.5 + v.get<double> () / 200.0, 0.0, 1.0);
	return (v.is_boolean () ? v.get<bool> () : v.get<double> () != 0) ? 1.0 : 0.0;
}

struct AutoPoint { FUnknown* po; double t, norm; };

std::vector<AutoPoint> pointsOf (Session& s, FUnknown* lane)
{
	std::vector<AutoPoint> v;
	if (!lane)
		return v;
	auto ctx = s.context (lane);
	for (auto c : Session::children (lane))
	{
		if (Introspect::className (c).find ("MParamEvent") == std::string::npos)
			continue;
		void* cp = Introspect::subobject (c, "Steinberg::ICurvePoint");
		if (!cp)
			continue;
		v.push_back ({c, Session::start (c, ctx), vcall<double> (cp, AutoSlot::GetValue)});
	}
	std::sort (v.begin (), v.end (), [] (auto& x, auto& y) { return x.t < y.t; });
	return v;
}

} // namespace

json getAutomation (const json& args, const TimeMap& tm)
{
	return run ([&] {
		Session s;
		AutoTarget a = autoTarget (s, args, false);
		double from = args.contains ("from") ? tm.parsePosition (args["from"]) : -1e18;
		double to = args.contains ("to") ? tm.parsePosition (args["to"]) : 1e18;
		json pts = json::array ();
		for (auto& p : pointsOf (s, a.lane))
			if (p.t >= from && p.t < to)
				pts.push_back ({{"id", idOf ("aut_", p.po)}, {"pos", tm.format (p.t)}, {"value", fromNorm (a, p.norm)},
				                {"normalized", std::round (p.norm * 10000.0) / 10000.0}});
		json out = {{"track", Session::name (a.track->po)}, {"param", args.value ("param", "volume")},
		            {"read", readState (a)}, {"points", pts}};
		if (a.lane)
			out["lane"] = Session::name (a.lane);
		return out;
	});
}

json writeAutomation (const json& args, const TimeMap& tm)
{
	return run ([&] {
		Session s;
		AutoTarget a = autoTarget (s, args, true);
		auto ctx = s.context (a.lane);
		double base = tm.secondsToBeats (tm.parsePosition (args.value ("start", json (1))));
		auto at = [&] (const json& e) {
			if (e.contains ("pos"))
				return tm.parsePosition (e["pos"]);
			return tm.beatsToSeconds (base + e.value ("start", 0.0));
		};
		std::vector<std::pair<double, double>> pts; // seconds, normalized
		for (auto& e : args.value ("points", json::array ()))
		{
			if (!e.contains ("value"))
				throw std::runtime_error ("each point needs a 'value'");
			pts.push_back ({at (e), toNorm (a, e["value"])});
		}
		for (auto& r : args.value ("ramps", json::array ()))
		{
			if (a.kind == 2)
				throw std::runtime_error ("mute has no ramps");
			double t0 = tm.secondsToBeats (at (r));
			double len = r.value ("length", 4.0), res = r.value ("resolution", 0.25);
			if (len <= 0 || res <= 0)
				throw std::runtime_error ("ramp length and resolution must be > 0");
			double v0 = toNorm (a, r.value ("from_value", json ())), v1 = toNorm (a, r.value ("to_value", json ()));
			std::string curve = r.value ("curve", "linear");
			int n = std::max (1, (int)std::round (len / res));
			for (int i = 0; i <= n; ++i)
			{
				double x = (double)i / n;
				double y = curve == "exponential" ? x * x : curve == "logarithmic" ? std::sqrt (x) : curve == "sine" ? 0.5 - 0.5 * std::cos (M_PI * x) : x;
				pts.push_back ({tm.beatsToSeconds (t0 + x * len), v0 + (v1 - v0) * y});
			}
		}
		if (pts.empty ())
			throw std::runtime_error ("nothing to write: give points or ramps");
		// An empty lane holds its first point's value back to the project start. Anchor the
		// channel's current value at the start so the written shape only changes from its
		// first point on (what Cubase does when you draw into an empty lane).
		json anchor;
		auto existing = pointsOf (s, a.lane);
		double first = 1e18;
		for (auto& p : pts)
			first = std::min (first, p.first);
		if (existing.empty () && first > 1e-6)
		{
			double n = a.kind == 0 ? std::clamp ((double)vcall<float> (a.strip.volume, AutoSlot::DbToPosition, (float)gainToDb (vcall<float> (a.strip.volume, MixSlot::GetGain))), 0.0, 1.0)
			         : a.kind == 1 ? (a.strip.pan ? (double)vcall<float> (a.strip.pan, MixSlot::GetNormalized) : 0.5)
			                       : (a.strip.mute && vcall<int32> (a.strip.mute, MixSlot::GetValue) != 0 ? 1.0 : 0.0);
			if (a.kind == 0 && vcall<float> (a.strip.volume, MixSlot::GetGain) <= 0.0f)
				n = 0.0;
			pts.push_back ({0.0, n});
			anchor = {{"pos", tm.format (0.0)}, {"value", fromNorm (a, n)}};
		}
		Edit e (s);
		int removed = 0;
		if (args.value ("mode", "add") == "replace")
		{
			double from = 1e18, to = -1e18;
			for (auto& p : pts)
				from = std::min (from, p.first), to = std::max (to, p.first);
			bool halfOpen = args.contains ("from") || args.contains ("to");
			if (args.contains ("from"))
				from = tm.parsePosition (args["from"]);
			if (halfOpen)
				to = args.contains ("to") ? tm.parsePosition (args["to"]) : 1e18;
			for (auto& p : pointsOf (s, a.lane))
				if (p.t >= from - 1e-9 && (halfOpen ? p.t < to - 1e-9 : p.t <= to + 1e-9))
					e.remove (ctx, p.po), ++removed;
		}
		for (auto& p : pts)
		{
			FUnknown* obj = s.create (kParamEventCID);
			FUnknown* po = qiNoRef (obj, kProjectObject2IID);
			void* cp = Introspect::subobject (obj, "Steinberg::ICurvePoint");
			if (!po || !cp)
				throw std::runtime_error ("internal: automation point interfaces missing");
			vcall<int32> (po, Slot::SetStart, ctx, p.first, (FUnknown*)nullptr);
			vcall<void> (cp, AutoSlot::SetValue, p.second);
			e.insert (ctx, obj);
		}
		e.commit ("MCP: Automation");
		if (args.contains ("read") || !readState (a))
			setReadState (a, args.value ("read", true));
		json out = {{"track", Session::name (a.track->po)}, {"lane", Session::name (a.lane)}, {"added", pts.size ()}, {"removed", removed},
		            {"read", readState (a)}};
		if (!anchor.is_null ())
			out["anchor"] = anchor;
		return out;
	});
}

//------------------------------------------------------------------------
// Markers (position markers and cycle markers on the marker track)
//------------------------------------------------------------------------
namespace {

const TUID kMarkerCID = INLINE_UID (0x0499AB46, 0x4C5F463D, 0x9BAF00E7, 0x04B52D35);      // MMarkerEvent
const TUID kRangeMarkerCID = INLINE_UID (0xB52FC642, 0xAA6F4D32, 0xAFA27CE2, 0x72C1F81B); // MRangeMarkerEvent
constexpr int kMarkerTrackSlot = 12; // IProject4: the marker track used for new markers

bool endsWith (const std::string& s, const char* suf)
{
	size_t n = strlen (suf);
	return s.size () >= n && s.compare (s.size () - n, n, suf) == 0;
}

/** The visible marker track; created (own undo step) when create is set and there is none. */
Node* markerTrack (Session& s, bool create)
{
	for (auto t : s.tracks ())
		if (endsWith (t->cls, "MMarkerTrackEvent"))
			return t;
	if (!create)
		return nullptr;
	FUnknown* trk = vcall<FUnknown*> (s.project, Slot::CreateTrack, "marker");
	if (!trk)
		throw std::runtime_error ("Cubase could not create a marker track");
	Edit e (s);
	e.insert (s.context (nullptr), trk);
	e.commit ("MCP: Markerspur anlegen");
	s.root = Node {};
	s.root.po = s.rootPO;
	s.root.cls = "MRoot";
	s.build (s.root, 0);
	for (auto t : s.tracks ())
		if (endsWith (t->cls, "MMarkerTrackEvent"))
			return t;
	throw std::runtime_error ("internal: new marker track not found");
}

json markerJson (FUnknown* m, FUnknown* ctx, const TimeMap& tm)
{
	std::string cls = Introspect::className (m);
	bool cycle = endsWith (cls, "MRangeMarkerEvent");
	json j = {{"id", idOf ("mrk_", m)}, {"name", Session::name (m)}, {"type", cycle ? "cycle" : "position"},
	          {"pos", tm.format (Session::start (m, ctx))}};
	if (cycle)
	{
		j["end"] = tm.format (Session::end (m, ctx));
		j["bars"] = std::round ((tm.secondsToBeats (Session::end (m, ctx)) - tm.secondsToBeats (Session::start (m, ctx))) /
		                        tm.barLengthBeats (tm.secondsToBeats (Session::start (m, ctx))) * 100.0) / 100.0;
	}
	return j;
}

std::vector<FUnknown*> markersOf (Node& mt)
{
	std::vector<FUnknown*> v;
	for (auto c : Session::children (mt.po))
	{
		std::string cls = Introspect::className (c);
		if (endsWith (cls, "MMarkerEvent") || endsWith (cls, "MRangeMarkerEvent"))
			v.push_back (c);
	}
	return v;
}

} // namespace

json getMarkers (const TimeMap& tm)
{
	return run ([&] {
		Session s;
		Node* mt = markerTrack (s, false);
		json list = json::array ();
		if (mt)
		{
			auto ctx = s.context (mt->po);
			std::vector<std::pair<double, json>> rows;
			for (auto m : markersOf (*mt))
				rows.push_back ({Session::start (m, ctx), markerJson (m, ctx, tm)});
			std::sort (rows.begin (), rows.end (), [] (auto& a, auto& b) { return a.first < b.first; });
			for (auto& r : rows)
				list.push_back (r.second);
		}
		json out = {{"markers", list}};
		if (!mt)
			out["note"] = "the project has no marker track yet; write_markers creates one";
		return out;
	});
}

json writeMarkers (const json& args, const TimeMap& tm)
{
	return run ([&] {
		Session s;
		Node* mt = markerTrack (s, args.contains ("add") && !args["add"].empty ());
		if (!mt)
			throw std::runtime_error ("the project has no marker track");
		auto ctx = s.context (mt->po);
		auto byId = [&] (const std::string& id) -> FUnknown* {
			for (auto m : markersOf (*mt))
				if (idOf ("mrk_", m) == id)
					return m;
			throw std::runtime_error ("no marker '" + id + "' (ids come from get_markers)");
		};
		Edit e (s);
		json added = json::array ();
		int updated = 0, deleted = 0;
		for (auto& d : args.value ("delete", json::array ()))
			e.remove (ctx, byId (d.get<std::string> ())), ++deleted;
		for (auto& u : args.value ("update", json::array ()))
		{
			FUnknown* m = byId (u.value ("id", ""));
			bool cycle = endsWith (Introspect::className (m), "MRangeMarkerEvent");
			if (u.contains ("end") && !cycle)
				throw std::runtime_error ("'end' only applies to cycle markers");
			double ns = u.contains ("pos") ? tm.parsePosition (u["pos"]) : Session::start (m, ctx);
			if (u.contains ("pos"))
				e.setStart (m, ctx, ns); // moves the whole marker (a cycle marker keeps its length)
			if (u.contains ("end"))
			{
				double ne = tm.parsePosition (u["end"]);
				if (ne <= ns)
					throw std::runtime_error ("'end' must be after the marker start");
				e.setEnd (m, ctx, ne);
			}
			if (u.contains ("name"))
				e.setName (m, ctx, u["name"].get<std::string> ());
			++updated;
		}
		for (auto& a : args.value ("add", json::array ()))
		{
			bool cycle = a.contains ("end");
			double st = tm.parsePosition (a.value ("pos", json ()));
			FUnknown* obj = s.create (cycle ? kRangeMarkerCID : kMarkerCID);
			FUnknown* po = qiNoRef (obj, kProjectObject2IID);
			if (!po)
				throw std::runtime_error ("internal: marker has no project object interface");
			vcall<int32> (po, Slot::SetStart, ctx, st, (FUnknown*)nullptr); // start first: setStart moves the whole range
			if (cycle)
			{
				double en = tm.parsePosition (a["end"]);
				if (en <= st)
					throw std::runtime_error ("cycle marker: 'end' must be after 'pos'");
				vcall<int32> (po, Slot::SetEnd, ctx, en, (FUnknown*)nullptr);
			}
			if (a.contains ("name"))
			{
				auto u = utf16 (a["name"].get<std::string> ());
				vcall<int32> (po, Slot::SetName, ctx, u.c_str (), (FUnknown*)nullptr);
			}
			e.insert (ctx, obj);
			added.push_back (markerJson (po, ctx, tm));
		}
		e.commit ("MCP: Marker");
		return json {{"added", added}, {"updated", updated}, {"deleted", deleted}};
	});
}

/** Start/end (seconds) of a marker by name: cycle markers give a range, position markers a point. */
bool findMarker (const std::string& name, double& start, double& end)
{
	bool found = false;
	std::string err;
	Introspect::runGuarded ([&] {
		Session s;
		Node* mt = markerTrack (s, false);
		if (!mt)
			return;
		auto ctx = s.context (mt->po);
		auto lower = [] (std::string x) { for (auto& c : x) c = (char)tolower ((unsigned char)c); return x; };
		for (auto m : markersOf (*mt))
			if (lower (Session::name (m)) == lower (name))
			{
				start = Session::start (m, ctx);
				end = endsWith (Introspect::className (m), "MRangeMarkerEvent") ? Session::end (m, ctx) : start;
				found = true;
				return;
			}
	}, err);
	return found;
}

} // namespace CubaseMcp::ProjectApi
