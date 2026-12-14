#pragma once

#include <array>

namespace snp {

// Feed-forward compressor with an RMS detector and a soft knee. Works in dB, no lookahead (no latency).
class Compressor {
public:
	void prepare(double sample_rate);
	void reset();

	// Returns the gain (linear) to apply to this sample. key scales what the detector hears (1 = the input):
	// below 1 a transient passes without pulling the gain down for the sound after it.
	float gain(float in, float threshold_db, float ratio, float knee_db, float makeup_db, float key = 1.0f);

	float reduction_db() const { return reduction_db_; }

private:
	float rms_coef_ = 0.0f;
	float attack_coef_ = 0.0f;
	float release_coef_ = 0.0f;
	float ms_ = 0.0f;
	float reduction_db_ = 0.0f;
};

// Peak limiter with a short lookahead. The lookahead is the only latency of Natural Depth besides the
// half-band filters.
class Limiter {
public:
	static constexpr int kMaxLookahead = 256; // 1 ms at 192 kHz fits

	void prepare(double sample_rate, double lookahead_ms);
	void reset();
	// Returns the limited sample; delayed gets the same sample unlimited (for a bypass with equal delay)
	float process(float in, float ceiling, float &delayed);

	int latency() const { return lookahead_; }

private:
	std::array<float, kMaxLookahead + 1> delay_{};
	std::array<float, kMaxLookahead + 1> required_{};
	std::array<float, kMaxLookahead + 1> box_{};
	int lookahead_ = 48;
	int pos_ = 0;
	int box_pos_ = 0;
	double box_sum_ = 0.0;
	float held_ = 1.0f;
	float release_coef_ = 0.0f;
};

} // namespace snp
