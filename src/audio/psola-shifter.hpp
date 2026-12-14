#pragma once

#include "pitch-detector-yin.hpp"
#include "smoothed-param.hpp"

#include <array>

namespace snp {

// Streaming TD-PSOLA (spec, Hito 2). Mono in, mono out, constant latency.
//
// Timeline: input sample n is written at index n; the output at the same moment is output-timeline
// sample t = n - latency(). Analysis marks (one per period, snapped to the energy peak) live in the
// input timeline; synthesis marks live in the output timeline, spaced by period / ratio. Each
// synthesis mark takes the nearest analysis mark that is already known and places a two-period Hann
// grain from it. The grain is read sample by sample as the output reaches it, so the only lookahead is
// the time needed to know the mark: about one longest period plus a quarter (the peak search).
//
// Resonance (Hito 4): each voiced grain reads its source compressed around the mark by the formant factor
// (< 1) and stretched back to the grain length, so the spectral envelope (the formants) scales by that factor
// while the grain spacing, and so the pitch, is untouched. The source span shrinks instead of the grain
// growing, so it needs no extra lookahead.
//
// Unvoiced segments use a fixed 5 ms grid with ratio 1 (synthesis marks snap to the analysis marks),
// which is an exact overlap-add of the input, and the output crossfades to the dry signal, delayed by
// the same latency.
class PsolaShifter {
public:
	static constexpr int kRing = 8192; // input history, power of two (enough for 70 Hz at 96 kHz)
	static constexpr int kMaxMarks = 128;
	static constexpr int kMaxGrains = 8;

	void prepare(double sample_rate, double f0_min_hz = 70.0, double f0_max_hz = 400.0);
	void reset();

	// Target pitch ratio (2^(semitones/12)); smoothed inside. Audio thread.
	void set_ratio(float ratio) { ratio_.set_target(ratio); }

	// Formant factor (1 = formants kept, 0.85 = 15 % lower); smoothed inside. Audio thread.
	void set_formant(float factor) { formant_.set_target(factor); }

	// The voicing classifier can forbid the shift (sibilants, plosives...): the output fades to the dry
	// signal even if YIN calls the segment voiced. Audio thread, any time.
	void set_allowed(bool allowed) { allowed_ = allowed; }

	float process(float in);

	int latency() const { return latency_; }
	const PitchDetectorYin &detector() const { return yin_; }
	float wet() const { return mix_.value(); }

private:
	struct Mark {
		long long pos = 0;
		float period = 0.0f;
		bool voiced = false;
	};
	struct Grain {
		long long out_start = 0;
		long long in_center = 0; // analysis mark the grain is taken from
		float rate = 1.0f;       // source samples read per output sample (the formant factor)
		int len = 0;
		bool active = false;
	};

	void make_marks();
	long long place_voiced_mark(long long last, float period, int q);
	void choose_polarity(float period);
	void push_mark(long long pos, float period, bool voiced);
	const Mark *nearest_mark(double s) const;
	void schedule(long long t);
	float hann(int i, int len) const;
	float read(double pos) const; // input history at a fractional position (cubic)

	double sample_rate_ = 48000.0;
	int latency_ = 0;
	int unvoiced_hop_ = 240;
	float max_period_ = 686.0f;

	std::array<float, kRing> ring_{};
	long long n_ = -1;

	PitchDetectorYin yin_;

	std::array<Mark, kMaxMarks> marks_{};
	long long mark_count_ = 0;
	long long pred_ = 0; // where the next analysis mark is expected
	bool was_voiced_ = false;
	float polarity_ = 1.0f; // sign of the peaks used as epochs, chosen at each voicing onset

	std::array<Grain, kMaxGrains> grains_{};
	double s_next_ = 0.0; // next synthesis mark (output timeline)
	float last_half_ = 240.0f;
	float mix_target_ = 0.0f;
	bool allowed_ = true;

	SmoothedParam ratio_, formant_, mix_;

	static constexpr int kHannSize = 1024;
	std::array<float, kHannSize + 2> hann_{};
};

} // namespace snp
