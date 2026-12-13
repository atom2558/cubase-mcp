// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Johann-Peter Hartmann
// Offline analysis of rendered audio files: loudness (ITU-R BS.1770 / EBU R128), peaks, spectrum,
// stereo image, a loudness timeline, and A/B comparison of two renders. No Cubase dependency.
#pragma once

#include "nlohmann/json.hpp"
#include <string>
#include <vector>

namespace CubaseMcp::Audio {

struct Buffer
{
	double sampleRate = 0;
	std::vector<std::vector<float>> channels; // [channel][frame], full scale = 1.0
	size_t frames () const { return channels.empty () ? 0 : channels[0].size (); }
	double seconds () const { return sampleRate > 0 ? frames () / sampleRate : 0; }
};

/** Reads WAV (PCM 8-32 bit, float 32/64, extensible, RF64) and AIFF/AIFC (PCM, sowt, fl32/fl64). Throws. */
Buffer read (const std::string& path);

/** A stretch of the file for the loudness timeline (seconds from the file start). */
struct Segment
{
	double from, to;
	std::string label;
};

/** Measures a buffer. Values that are -inf (silence) are null. */
nlohmann::json analyze (const Buffer& b, const std::vector<Segment>& timeline = {});

/** Changes from 'before' to 'after' (after minus before), including the level of the difference signal.
    The timeline of 'after' (if any) gets a change_lu per segment. */
nlohmann::json compare (const Buffer& before, const nlohmann::json& beforeResult, const Buffer& after,
                        nlohmann::json& afterResult, const std::vector<Segment>& timeline = {});

/** Equal segments for a file without musical positions: about 'count' pieces of at least 0.5 s. */
std::vector<Segment> evenSegments (double seconds, int count = 16);

} // namespace CubaseMcp::Audio
