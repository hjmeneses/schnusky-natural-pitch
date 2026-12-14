#pragma once

#include "biquad.hpp"

#include <array>

namespace snp {

// YIN over the recent past (spec, Hito 2): the estimate is applied to the grain being placed now, so
// the analysis adds no latency. Runs on a decimated copy (~12 kHz) and refines the lag at full rate.
// Fixed-size storage: no allocation after prepare().
class PitchDetectorYin {
public:
	static constexpr int kMaxDecimated = 2048; // decimated history (power of two)
	static constexpr int kMaxLag = 512;        // decimated lags: 70 Hz at 12 kHz needs ~172

	void prepare(double sample_rate, double f0_min_hz, double f0_max_hz);
	void reset();

	// Feed one input sample. `history` is the caller's full-rate ring (mask = size - 1) that already
	// holds this sample at index `pos`; it is used for the full-rate refinement.
	// Returns true when a new estimate was made.
	bool push(float in, const float *history, int mask, long long pos);

	bool voiced() const { return voiced_; }
	float period() const { return period_; } // full-rate samples (last voiced estimate)
	float f0_hz() const { return voiced_ ? static_cast<float>(sample_rate_ / period_) : 0.0f; }
	float aperiodicity() const { return aperiodicity_; } // YIN d'(tau) at the chosen lag, 0..1+

	int hop() const { return hop_; }

private:
	void analyze(const float *history, int mask, long long pos);
	float full_rate_diff(const float *history, int mask, long long pos, int lag) const;

	double sample_rate_ = 48000.0;
	int decim_ = 4;
	int lag_min_ = 30;  // decimated
	int lag_max_ = 172; // decimated
	int window_ = 172;  // decimated integration window (one longest period; window + lag = 2 periods)
	int hop_ = 256;     // full-rate samples between estimates
	int phase_ = 0;
	int hop_counter_ = 0;

	Biquad lp1_, lp2_; // anti-alias / formant suppression before decimation
	std::array<float, kMaxDecimated> dec_{};
	long long dec_pos_ = -1;
	std::array<float, kMaxLag + 2> d_{};

	bool voiced_ = false;
	float period_ = 0.0f;
	float aperiodicity_ = 1.0f;
	float level_ = 0.0f; // mean square of the decimated window
};

} // namespace snp
