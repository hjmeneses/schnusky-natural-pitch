#include "saturator.hpp"

#include <cmath>
#include <numbers>

namespace snp {

namespace {

double acc_num(double q, int order, int c)
{
	double acc = 0.0, term = 0.0;
	int i = 0, sign = 1;
	do {
		term = std::pow(q, i * (i + 1)) * std::sin((i * 2 + 1) * c * std::numbers::pi / order) * sign;
		acc += term;
		sign = -sign;
		++i;
	} while (std::fabs(term) > 1e-100 && i < 64);
	return acc;
}

double acc_den(double q, int order, int c)
{
	double acc = 0.0, term = 0.0;
	int i = 1, sign = -1;
	do {
		term = std::pow(q, i * i) * std::cos(i * 2 * c * std::numbers::pi / order) * sign;
		acc += term;
		sign = -sign;
		++i;
	} while (std::fabs(term) > 1e-100 && i < 64);
	return acc;
}

} // namespace

std::array<double, HalfBand::kCoefs> HalfBand::design(double transition)
{
	double k = std::tan((1.0 - transition * 2.0) * std::numbers::pi / 4.0);
	k *= k;
	const double kksqrt = std::pow(1.0 - k * k, 0.25);
	const double e = 0.5 * (1.0 - kksqrt) / (1.0 + kksqrt);
	const double e2 = e * e, e4 = e2 * e2;
	const double q = e * (1.0 + e4 * (2.0 + e4 * (15.0 + 150.0 * e4)));

	const int order = kCoefs * 2 + 1;
	std::array<double, kCoefs> out{};
	for (int index = 0; index < kCoefs; ++index) {
		const int c = index + 1;
		const double num = acc_num(q, order, c) * std::pow(q, 0.25);
		const double den = acc_den(q, order, c) + 0.5;
		const double ww = num / den;
		const double wwsq = ww * ww;
		const double x = std::sqrt((1.0 - wwsq * k) * (1.0 - wwsq / k)) / (1.0 + wwsq);
		out[index] = (1.0 - x) / (1.0 + x);
	}
	return out;
}

void HalfBand::reset()
{
	x_.fill(0.0);
	y_.fill(0.0);
}

void HalfBand::run_paths(double &even, double &odd)
{
	for (int i = 0; i < kCoefs; i += 2) {
		double t = (even - y_[i]) * coefs_[i] + x_[i];
		x_[i] = even;
		y_[i] = t;
		even = t;

		t = (odd - y_[i + 1]) * coefs_[i + 1] + x_[i + 1];
		x_[i + 1] = odd;
		y_[i + 1] = t;
		odd = t;
	}
}

void HalfBand::upsample(float in, float &out0, float &out1)
{
	double even = in, odd = in;
	run_paths(even, odd);
	out0 = static_cast<float>(even);
	out1 = static_cast<float>(odd);
}

float HalfBand::downsample(float in0, float in1)
{
	double even = in1, odd = in0;
	run_paths(even, odd);
	return static_cast<float>(0.5 * (even + odd));
}

void Saturator::prepare()
{
	// 0.04 transition at 2x: flat to ~0.46 fs/2 of the base rate (22 kHz at 48 kHz), ~ -70 dB stop band
	const auto c = HalfBand::design(0.04);
	up_.set_coefs(c);
	down_.set_coefs(c);
	reset();
}

void Saturator::reset()
{
	up_.reset();
	down_.reset();
	dc_x_ = dc_y_ = 0.0f;
}

float Saturator::shape(float x, float drive)
{
	// Unity gain for small signals; a slight bias adds the even harmonics heard as "warm"
	constexpr float bias = 0.12f;
	const float y = std::tanh(drive * (x + bias)) - std::tanh(drive * bias);
	return y / drive;
}

float Saturator::process(float in, float warmth)
{
	// The filters always run, so delay and state do not jump when warmth goes to or from zero
	float a, b;
	up_.upsample(in, a, b);
	if (warmth > 1e-4f) {
		const float drive = 1.0f + 5.0f * warmth;
		a += warmth * (shape(a, drive) - a);
		b += warmth * (shape(b, drive) - b);
	}
	const float y = down_.downsample(a, b);

	// DC blocker for the offset the bias leaves (~5 Hz); always on for the same reason
	const float out = y - dc_x_ + 0.9993f * dc_y_;
	dc_x_ = y;
	dc_y_ = out;
	return out;
}

} // namespace snp
