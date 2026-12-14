#pragma once

#include <cmath>
#include <numbers>

namespace snp {

// RBJ cookbook biquad, transposed direct form II. Coefficients in double, state in double:
// low shelves at 100-250 Hz with 48 kHz are sensitive to rounding in float.
class Biquad {
public:
	void set_highpass(double fs, double f0, double q)
	{
		const double w0 = 2.0 * std::numbers::pi * f0 / fs;
		const double cw = std::cos(w0), alpha = std::sin(w0) / (2.0 * q);
		set((1.0 + cw) / 2.0, -(1.0 + cw), (1.0 + cw) / 2.0, 1.0 + alpha, -2.0 * cw, 1.0 - alpha);
	}

	void set_lowpass(double fs, double f0, double q)
	{
		const double w0 = 2.0 * std::numbers::pi * f0 / fs;
		const double cw = std::cos(w0), alpha = std::sin(w0) / (2.0 * q);
		set((1.0 - cw) / 2.0, 1.0 - cw, (1.0 - cw) / 2.0, 1.0 + alpha, -2.0 * cw, 1.0 - alpha);
	}

	void set_low_shelf(double fs, double f0, double gain_db, double slope = 1.0)
	{
		const double a = std::pow(10.0, gain_db / 40.0);
		const double w0 = 2.0 * std::numbers::pi * f0 / fs;
		const double cw = std::cos(w0), sw = std::sin(w0);
		const double alpha = sw / 2.0 * std::sqrt((a + 1.0 / a) * (1.0 / slope - 1.0) + 2.0);
		const double sa = 2.0 * std::sqrt(a) * alpha;
		set(a * ((a + 1.0) - (a - 1.0) * cw + sa), 2.0 * a * ((a - 1.0) - (a + 1.0) * cw),
		    a * ((a + 1.0) - (a - 1.0) * cw - sa), (a + 1.0) + (a - 1.0) * cw + sa,
		    -2.0 * ((a - 1.0) + (a + 1.0) * cw), (a + 1.0) + (a - 1.0) * cw - sa);
	}

	void set_peak(double fs, double f0, double q, double gain_db)
	{
		const double a = std::pow(10.0, gain_db / 40.0);
		const double w0 = 2.0 * std::numbers::pi * f0 / fs;
		const double cw = std::cos(w0), alpha = std::sin(w0) / (2.0 * q);
		set(1.0 + alpha * a, -2.0 * cw, 1.0 - alpha * a, 1.0 + alpha / a, -2.0 * cw, 1.0 - alpha / a);
	}

	void reset() { z1_ = z2_ = 0.0; }

	float process(float in)
	{
		const double x = in;
		const double y = b0_ * x + z1_;
		z1_ = b1_ * x - a1_ * y + z2_;
		z2_ = b2_ * x - a2_ * y;
		return static_cast<float>(y);
	}

	// Magnitude response at frequency f, for tests
	double magnitude(double fs, double f) const
	{
		const double w = 2.0 * std::numbers::pi * f / fs;
		const double c1 = std::cos(w), s1 = std::sin(w), c2 = std::cos(2 * w), s2 = std::sin(2 * w);
		const double nr = b0_ + b1_ * c1 + b2_ * c2, ni = -(b1_ * s1 + b2_ * s2);
		const double dr = 1.0 + a1_ * c1 + a2_ * c2, di = -(a1_ * s1 + a2_ * s2);
		return std::sqrt((nr * nr + ni * ni) / (dr * dr + di * di));
	}

private:
	void set(double b0, double b1, double b2, double a0, double a1, double a2)
	{
		b0_ = b0 / a0;
		b1_ = b1 / a0;
		b2_ = b2 / a0;
		a1_ = a1 / a0;
		a2_ = a2 / a0;
	}

	double b0_ = 1.0, b1_ = 0.0, b2_ = 0.0, a1_ = 0.0, a2_ = 0.0;
	double z1_ = 0.0, z2_ = 0.0;
};

} // namespace snp
