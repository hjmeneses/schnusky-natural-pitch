#pragma once

#include <memory>

namespace snp {

// Creative pitch mode (spec, Hito 4): Signalsmith Stretch (MIT, third-party/signalsmith-stretch) as the
// pitch engine, for shifts down to -12 semitones that PSOLA would make sound synthetic. Spectral, so it has
// a much longer latency than PSOLA; formants follow the Resonance factor with the pitch compensated.
//
// Mono in, mono out, one sample per call, constant latency. prepare() allocates; process() and the setters
// do not (the library's buffers are sized in prepare and only reused).
class StretchShifter {
public:
	StretchShifter();
	~StretchShifter();
	StretchShifter(const StretchShifter &) = delete;
	StretchShifter &operator=(const StretchShifter &) = delete;

	// block_seconds: analysis window. 80 ms holds about 7 periods of a 90 Hz voice, enough for -12 st; longer
	// windows smear each frame over more time, which listeners hear as a wider, roomier voice.
	void prepare(double sample_rate, double block_seconds);
	void reset();

	// Audio thread
	void set_semitones(float semitones);
	void set_formant(float factor); // 1 = formants kept at the original place, < 1 = lower (Resonance)
	void set_f0(float hz);          // the voice's F0 from YIN for the formant analysis; 0 = let it guess
	float process(float in);

	int latency() const { return latency_; }

private:
	struct Impl;
	std::unique_ptr<Impl> impl_;
	int latency_ = 0;
	double sample_rate_ = 48000.0;
	float semitones_ = 0.0f, formant_ = 1.0f, f0_ = 0.0f;
};

} // namespace snp
