// SPDX-License-Identifier: Apache-2.0
// Checks the musical analysis (source/music_analysis.cpp) on notes with known answers; no Cubase needed.
#include "music_analysis.h"

#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

using namespace CubaseMcp::Music;

static int failures = 0;
static void check (const char* name, bool ok, const std::string& detail = "")
{
	failures += !ok;
	printf ("%s %s%s%s\n", ok ? "ok  " : "FAIL", name, detail.empty () ? "" : ": ", detail.c_str ());
}

static std::vector<Note> chord (std::vector<int> pitches, double start, double len, int vel = 90)
{
	std::vector<Note> v;
	for (int p : pitches)
		v.push_back ({p, start, start + len, vel, 1});
	return v;
}
static void add (std::vector<Note>& a, const std::vector<Note>& b) { a.insert (a.end (), b.begin (), b.end ()); }

int main ()
{
	// --- chords ---------------------------------------------------------------------------
	auto c = chordIn (chord ({48, 52, 55, 60}, 0, 4), 0, 4);
	check ("C major triad", c.known && c.name == "C" && c.confidence > 0.7, c.name + " " + std::to_string (c.confidence));
	c = chordIn (chord ({48, 57, 64, 69}, 0, 4), 0, 4);
	check ("A minor over C in the bass is Am/C", c.name == "Am/C", c.name);
	c = chordIn (chord ({48, 52, 55, 57}, 0, 4), 0, 4); // C E G A: C6 or Am7 over C
	bool hasOther = false;
	for (auto& a : c.alternatives)
		hasOther |= (a == "C6" || a == "Am7/C");
	check ("C E G A reads C6 or Am7/C, the other one offered as alternative", (c.name == "C6" || c.name == "Am7/C") && hasOther,
	       c.name + (c.alternatives.empty () ? "" : " alt " + c.alternatives[0]));
	c = chordIn (chord ({43, 59, 62, 65}, 0, 4), 0, 4);
	check ("G7 (G B D F)", c.name == "G7", c.name);
	c = chordIn (chord ({52, 55, 60}, 0, 4), 0, 4);
	check ("first inversion C/E", c.name == "C/E", c.name);
	c = chordIn (chord ({45, 48, 52, 55}, 0, 4), 0, 4);
	check ("Am7 (A C E G)", c.name == "Am7", c.name);
	{
		// a sustained Dm pad for two bars with a moving melody on top; the melody's passing notes stay short
		auto n = chord ({50, 53, 57}, 0, 8);
		int mel[] = {74, 76, 77, 79, 81, 79, 77, 76};
		for (int i = 0; i < 8; ++i)
			n.push_back ({mel[i], (double)i, i + 0.5, 80, 1});
		auto a = chordIn (n, 0, 4), b = chordIn (n, 4, 8);
		check ("sustained Dm under a melody: both bars read Dm", a.name == "Dm" && b.name == "Dm", a.name + " / " + b.name);
	}
	c = chordIn (chord ({60}, 0, 4), 0, 4);
	check ("a single note is not enough for a chord", !c.known && !c.why.empty (), c.why);
	c = chordIn (chord ({48, 55}, 0, 4), 0, 4);
	check ("a fifth alone is not enough for a chord", !c.known, c.why);
	c = chordIn ({}, 0, 4);
	check ("silence: no chord", !c.known);

	// --- keys -----------------------------------------------------------------------------
	std::vector<Note> cmaj;
	{
		int prog[4][3] = {{48, 52, 55}, {53, 57, 60}, {55, 59, 62}, {48, 52, 55}}; // C F G C
		for (int i = 0; i < 4; ++i)
			add (cmaj, chord ({prog[i][0], prog[i][1], prog[i][2]}, i * 4.0, 4));
	}
	auto k = keysIn (cmaj, 0, 16);
	check ("C F G C is in C major", k[0].name == "C major", k[0].name + " " + std::to_string (k[0].score));
	{
		std::vector<Note> pop; // Am F C G: the vi-IV-I-V loop is as much A minor as C major
		int prog[4][3] = {{45, 48, 52}, {41, 45, 48}, {48, 52, 55}, {43, 47, 50}};
		for (int i = 0; i < 4; ++i)
			add (pop, chord ({prog[i][0], prog[i][1], prog[i][2]}, i * 4.0, 4));
		auto kp = keysIn (pop, 0, 16);
		check ("Am F C G: C major and A minor are the two candidates, close together",
		       relativeKeys (kp[0], kp[1]) && kp[0].score - kp[1].score < 0.15, kp[0].name + " " + std::to_string (kp[0].score) + ", " + kp[1].name + " " + std::to_string (kp[1].score));
	}
	std::vector<Note> amin;
	{
		int prog[4][3] = {{45, 48, 52}, {50, 53, 57}, {52, 56, 59}, {45, 48, 52}}; // Am Dm E Am (G# from the E chord)
		for (int i = 0; i < 4; ++i)
			add (amin, chord ({prog[i][0], prog[i][1], prog[i][2]}, i * 4.0, 4));
	}
	k = keysIn (amin, 0, 16);
	check ("Am Dm E Am is in A minor", k[0].name == "A minor", k[0].name);
	{
		// modulation: four bars C major, then four bars in E major (E A B E)
		auto n = cmaj;
		int prog[4][3] = {{52, 56, 59}, {57, 61, 64}, {59, 63, 66}, {52, 56, 59}};
		for (int i = 0; i < 4; ++i)
			add (n, chord ({prog[i][0], prog[i][1], prog[i][2]}, 16 + i * 4.0, 4));
		auto first = keysIn (n, 0, 16), second = keysIn (n, 16, 32);
		check ("modulation: C major, then E major", first[0].name == "C major" && second[0].name == "E major", first[0].name + " -> " + second[0].name);
	}
	check ("three pitch classes are too few for a key", !keyEvidence (chord ({48, 52, 55}, 0, 16), 0, 16).empty ());
	check ("a progression is enough for a key", keyEvidence (cmaj, 0, 16).empty (), keyEvidence (cmaj, 0, 16));

	// --- percussion -----------------------------------------------------------------------
	std::vector<Note> drums;
	for (int i = 0; i < 16; ++i)
	{
		drums.push_back ({36, i * 1.0, i + 0.1, 110, 1});
		drums.push_back ({42, i + 0.5, i + 0.6, 80, 1});
		if (i % 2)
			drums.push_back ({38, (double)i, i + 0.1, 100, 1});
	}
	check ("a drum pattern on channel 1 is unpitched", !unpitched (drums).empty (), unpitched (drums));
	auto ch10 = chord ({60, 64, 67}, 0, 4);
	for (auto& n : ch10)
		n.channel = 10;
	check ("channel 10 is unpitched", unpitched (ch10) == "MIDI channel 10 (drums)");
	std::vector<Note> stacc;
	for (int i = 0; i < 16; ++i)
		stacc.push_back ({40 + (i % 5) * 2, i * 0.5, i * 0.5 + 0.1, 90, 1});
	check ("a staccato bass line with five pitches stays pitched", unpitched (stacc).empty (), unpitched (stacc));
	check ("a chord progression is pitched", unpitched (cmaj).empty ());

	// --- groove ---------------------------------------------------------------------------
	BarStart four = [] (double b) { return std::floor (b / 4.0 + 1e-9) * 4.0; };
	{
		// a reference groove with known offsets: every second 16th 0.04 beats late, downbeats 0.01 early
		std::vector<Hit> ref;
		for (int bar = 0; bar < 4; ++bar)
			for (int s = 0; s < 16; ++s)
				ref.push_back ({bar * 4 + s * 0.25 + (s % 2 ? 0.04 : (s % 4 == 0 ? -0.01 : 0.0)), s % 4 == 0 ? 110 : 70});
		auto g = extractGroove (ref, 0.25, four);
		double off1 = 0, off0 = 0;
		for (auto& sl : g.slots)
		{
			if (sl.slot == 1)
				off1 = sl.offset;
			if (sl.slot == 0)
				off0 = sl.offset;
		}
		check ("known offsets come back per slot", std::fabs (off1 - 0.04) < 1e-6 && std::fabs (off0 + 0.01) < 1e-6,
		       std::to_string (off0) + " " + std::to_string (off1));
		check ("a consistent groove has high confidence", g.confidence > 0.8, std::to_string (g.confidence));
		check ("accents per slot (downbeats louder)", g.slots[0].velocity > 100 && g.slots[1].velocity < 80);
		// transfer onto straight 16ths of another track at full and half strength
		double full = grooveTarget (4 + 0.25, g, 1.0, four), half = grooveTarget (4 + 0.25, g, 0.5, four);
		check ("strength 1 moves a note onto the reference hit", std::fabs (full - 4.29) < 1e-6, std::to_string (full));
		check ("strength 0.5 moves it half way", std::fabs (half - 4.27) < 1e-6, std::to_string (half));
		check ("strength 0 leaves it", std::fabs (grooveTarget (4.25, g, 0.0, four) - 4.25) < 1e-9);
		// missing beats: the reference has nothing at bar 9, the slot's average is used instead
		bool exact = true;
		double miss = grooveTarget (32.25, g, 1.0, four, &exact);
		check ("a missing beat falls back to the slot's mean offset", !exact && std::fabs (miss - 32.29) < 1e-6, std::to_string (miss));
	}
	{
		// swing: second eighth of each beat a triplet late (2/3 of the beat)
		std::vector<Hit> sw;
		for (int b = 0; b < 16; ++b)
		{
			sw.push_back ({(double)b, 100});
			sw.push_back ({b + 2.0 / 3.0, 80});
		}
		auto g = extractGroove (sw, 0.5, four);
		check ("triplet swing reads about 66.7 %", g.swingKnown && std::fabs (g.swingPercent - 66.7) < 0.2, std::to_string (g.swingPercent));
		std::vector<Hit> straight;
		for (int b = 0; b < 32; ++b)
			straight.push_back ({b * 0.5, 100});
		auto st = extractGroove (straight, 0.5, four);
		check ("straight eighths read 50 %", st.swingKnown && std::fabs (st.swingPercent - 50) < 0.1, std::to_string (st.swingPercent));
	}
	{
		// meter change: 3/4 from bar 5 (beat 16); slots count from each bar's downbeat
		BarStart mixed = [] (double b) { return b < 16 ? std::floor (b / 4.0 + 1e-9) * 4.0 : 16 + std::floor ((b - 16) / 3.0 + 1e-9) * 3.0; };
		int slot = -1;
		gridPosition (19.0, 1.0, mixed, &slot);
		check ("after a change to 3/4 the slot counts from the new bar line", slot == 0, std::to_string (slot));
		gridPosition (15.98, 0.25, mixed, &slot);
		check ("a hit just before a bar line belongs to the next downbeat", slot == 0, std::to_string (slot));
	}
	{
		// 7/8 (3.5 quarters a bar) with a quarter grid: the next bar line is nearer than the bar's last quarter
		BarStart seven = [] (double b) { return std::floor (b / 3.5 + 1e-9) * 3.5; };
		int slot = -1;
		double p = gridPosition (3.45, 1.0, seven, &slot);
		check ("7/8, quarter grid: 0.05 before the bar line snaps to it", std::fabs (p - 3.5) < 1e-9 && slot == 0, std::to_string (p));
		p = gridPosition (2.9, 1.0, seven, &slot);
		check ("7/8, quarter grid: near the bar's last quarter stays there", std::fabs (p - 3.0) < 1e-9 && slot == 3, std::to_string (p));
	}
	{
		std::vector<Hit> few = {{0.02, 100}, {1.0, 100}};
		auto g = extractGroove (few, 0.25, four);
		check ("two hits are not a groove", g.confidence == 0 && !g.why.empty (), g.why);
	}

	printf ("\n%d failure(s)\n", failures);
	return failures ? 1 : 0;
}
