#pragma once

#include "biquad.hpp"

#include <array>
#include <cstdint>

namespace snp {

// What kind of sound the voice is making (spec, Hito 3)
enum class Sound : uint8_t { Silence, Breath, Fricative, Plosive, Nasal, Vowel };
inline constexpr int kSoundCount = 6;

// Classifies the input in 2.5 ms frames from cheap features: energy against the running speech level,
// the share under 400 Hz, the share in 4-8 kHz, zero crossings, onsets and YIN's voicing. No allocation; the history is a fixed ring of frames.
//
// It runs on the input, which the pitch stage delays by its latency, so the class of the sample the
// output is playing right now is already known with time to spare: at() asks for the input sample
// `delay` samples ago. That lookahead lets every transition start a few ms before the boundary.
class VoicingDetector {
public:
	static constexpr int kHistory = 96; // frames (240 ms: covers the widest Creative window)
	static constexpr int kWindow = 4;   // frames per feature window (10 ms)

	void prepare(double sample_rate);
	void reset();

	// periodic: YIN's voicing right now. It lags ~15 ms, so it only separates quiet breaths from quiet
	// vowels, which last much longer than that.
	void push(float in, bool periodic);

	// Class of input sample n - delay (n = the last pushed). Frames not decided yet give the latest class.
	Sound at(int delay) const;
	Sound latest() const { return current_; }

	// Shortest delay at() can answer exactly
	int min_delay() const { return 2 * hop_; }
	// Longest delay at() still remembers
	int max_delay() const { return (kHistory - 2) * hop_; }

	// Smoothed speech level, dBFS (for tests and the editor)
	float speech_db() const { return speech_db_; }

private:
	struct Frame {
		float e_full = 0.0f, e_vlow = 0.0f, e_high = 0.0f;
		int crossings = 0;
	};

	void end_frame();
	Sound classify();

	int hop_ = 120;
	float frame_s_ = 0.0025f;

	Biquad hp_, vlp_, band_hp_, band_lp_;
	Frame acc_{};
	bool periodic_ = false;
	int count_ = 0;
	float last_sign_ = 0.0f;
	long long n_ = -1;

	std::array<Frame, kHistory> frames_{};
	std::array<Sound, kHistory> classes_{};
	long long frame_count_ = 0; // frames completed
	long long classified_ = -1; // last frame with a class

	Sound current_ = Sound::Silence;
	Sound candidate_ = Sound::Silence;
	int candidate_frames_ = 0;
	int plosive_hold_ = 0;
	float speech_db_ = -25.0f;
};

} // namespace snp
