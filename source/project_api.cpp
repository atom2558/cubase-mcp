// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Johann-Peter Hartmann
#include "project_api.h"
#include "introspect.h"

#include "pluginterfaces/base/funknown.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <map>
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
		if (ends ("MDeviceTrackEvent")) { type = "device"; return Kind::Other; }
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
		j["notes"] = (int)Session::children (p.po).size ();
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
			for (auto n : Session::children (p->po))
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
		// target part: an existing MIDI part that contains the range start, else a new one on bar lines
		FUnknown* part = nullptr; // IProjectObject2
		bool created = false;
		for (auto p : midiParts (t))
			if (Session::start (p->po, tctx) <= startS + 1e-9 && startS < Session::end (p->po, tctx) - 1e-9)
			{
				part = p->po;
				break;
			}
		if (!part) // continue a part that ends exactly where the new range starts
			for (auto p : midiParts (t))
				if (std::fabs (Session::end (p->po, tctx) - startS) < 1e-6)
				{
					part = p->po;
					break;
				}
		if (!part)
		{
			double ps = tm.barStartBeats (startB);
			double pe = tm.barStartBeats (rangeEndB - 1e-6);
			pe += tm.barLengthBeats (pe);
			FUnknown* mp = s.create (kMidiPartCID); // IMidiPart
			vcall<int32> (mp, Slot::InitContent, (FUnknown*)nullptr, mp);
			part = qiNoRef (mp, kProjectObject2IID);
			vcall<int32> (part, Slot::SetStart, tctx, tm.beatsToSeconds (ps), (FUnknown*)nullptr);
			vcall<int32> (part, Slot::SetEnd, tctx, tm.beatsToSeconds (pe), (FUnknown*)nullptr);
			Edit e (s);
			e.insert (tctx, mp);
			e.commit ("MCP: MIDI-Part anlegen");
			created = true;
		}
		auto pctx = s.context (part);
		Edit e (s);
		if (Session::end (part, tctx) < rangeEndS - 1e-9)
			e.setEnd (part, tctx, tm.beatsToSeconds (tm.barStartBeats (rangeEndB - 1e-6) + tm.barLengthBeats (rangeEndB - 1e-6)));
		int removed = 0;
		if (mode == "replace")
			for (auto n : Session::children (part))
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
				for (auto n : Session::children (p->po))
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

json addTrack (const json& args)
{
	return run ([&] {
		Session s;
		std::string type = args.value ("type", "midi");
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

} // namespace CubaseMcp::ProjectApi
