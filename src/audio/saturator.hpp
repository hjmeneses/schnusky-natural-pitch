#pragma once

#include <array>

namespace snp {

// 2x oversampling with polyphase IIR half-band filters (two all-pass paths). The coefficients come
// from the elliptic design by Valenzuela and Constantinides, the same one HIIR uses. Group delay is a
// few samples, unlike a linear-phase FIR, so it fits the 2 ms budget of Natural Depth.
class HalfBand {
public:
	static constexpr int kCoefs = 8;

	// transition: normalized transition band width (0 < t < 0.5)
	static std::array<double, kCoefs> design(double transition);

	void set_coefs(const std::array<double, kCoefs> &c) { coefs_ = c; }
	void reset();

	// One input sample at the base rate gives two at twice the rate
	void upsample(float in, float &out0, float &out1);
	// Two samples at twice the rate give one at the base rate
	float downsample(float in0, float in1);

private:
	void run_paths(double &even, double &odd);

	std::array<double, kCoefs> coefs_{};
	std::array<double, kCoefs> x_{};
	std::array<double, kCoefs> y_{};
};

class Saturator {
public:
	void prepare();
	void reset();

	// warmth 0..1: drive and wet amount of the soft clipper
	float process(float in, float warmth);

private:
	static float shape(float x, float drive);

	HalfBand up_;
	HalfBand down_;
	float dc_x_ = 0.0f;
	float dc_y_ = 0.0f;
};

} // namespace snp
