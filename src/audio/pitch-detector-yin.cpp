#include "pitch-detector-yin.hpp"

#include <algorithm>
#include <cmath>

namespace snp {

namespace {
constexpr float kThreshold = 0.15f;  // YIN absolute threshold for the first dip
constexpr float kVoicedOn = 0.20f;   // aperiodicity to enter voiced (hysteresis)
constexpr float kVoicedOff = 0.35f;  // aperiodicity to leave voiced
constexpr float kMinLevel = 3.2e-6f; // ~ -55 dBFS mean square: quieter than this is never voiced
} // namespace

void PitchDetectorYin::prepare(double sample_rate, double f0_min_hz, double f0_max_hz)
{
	sample_rate_ = sample_rate;
	decim_ = std::max(1, static_cast<int>(std::lround(sample_rate / 12000.0)));
	const double fs_d = sample_rate / decim_;
	lag_max_ = std::min(kMaxLag, static_cast<int>(std::ceil(fs_d / f0_min_hz)) + 1);
	lag_min_ = std::max(2, static_cast<int>(std::floor(fs_d / f0_max_hz)));
	window_ = lag_max_;
	hop_ = std::max(64, static_cast<int>(std::lround(sample_rate * 0.005))); // every ~5 ms

	// 4th-order Butterworth low-pass at 1.2 kHz: keeps F0 and the first harmonics, drops formants
	const double fc = std::min(1200.0, fs_d * 0.4);
	lp1_.set_lowpass(sample_rate, fc, 0.5412);
	lp2_.set_lowpass(sample_rate, fc, 1.3066);
	reset();
}

void PitchDetectorYin::reset()
{
	lp1_.reset();
	lp2_.reset();
	dec_.fill(0.0f);
	dec_pos_ = -1;
	phase_ = 0;
	hop_counter_ = 0;
	voiced_ = false;
	period_ = static_cast<float>(sample_rate_ / 120.0);
	aperiodicity_ = 1.0f;
	level_ = 0.0f;
}

bool PitchDetectorYin::push(float in, const float *history, int mask, long long pos)
{
	const float lp = lp2_.process(lp1_.process(in));
	if (++phase_ >= decim_) {
		phase_ = 0;
		++dec_pos_;
		dec_[static_cast<size_t>(dec_pos_ & (kMaxDecimated - 1))] = lp;
	}
	if (++hop_counter_ < hop_)
		return false;
	hop_counter_ = 0;
	if (dec_pos_ < window_ + lag_max_)
		return false; // not enough history yet
	analyze(history, mask, pos);
	return true;
}

float PitchDetectorYin::full_rate_diff(const float *history, int mask, long long pos, int lag) const
{
	// Same span as the decimated window, at full rate, ending at pos
	const int w = window_ * decim_;
	float sum = 0.0f;
	const long long start = pos - w - lag + 1;
	for (int j = 0; j < w; ++j) {
		const float a = history[(start + j) & mask];
		const float b = history[(start + j + lag) & mask];
		const float d = a - b;
		sum += d * d;
	}
	return sum;
}

void PitchDetectorYin::analyze(const float *history, int mask, long long pos)
{
	const int dmask = kMaxDecimated - 1;
	const long long start = dec_pos_ - window_ - lag_max_ + 1; // oldest sample used

	// Level of the window (for the silence gate)
	float energy = 0.0f;
	for (int j = 0; j < window_; ++j) {
		const float x = dec_[static_cast<size_t>((start + lag_max_ + j) & dmask)];
		energy += x * x;
	}
	level_ = energy / static_cast<float>(window_);

	// Difference function and cumulative mean normalized difference d'(tau)
	d_[0] = 1.0f;
	float running = 0.0f;
	for (int tau = 1; tau <= lag_max_; ++tau) {
		float sum = 0.0f;
		for (int j = 0; j < window_; ++j) {
			const float a = dec_[static_cast<size_t>((start + j) & dmask)];
			const float b = dec_[static_cast<size_t>((start + j + tau) & dmask)];
			const float d = a - b;
			sum += d * d;
		}
		running += sum;
		d_[static_cast<size_t>(tau)] = running > 0.0f ? sum * static_cast<float>(tau) / running : 1.0f;
	}

	// First dip below the threshold (then its local minimum); otherwise the global minimum
	int best = -1;
	for (int tau = lag_min_; tau < lag_max_; ++tau) {
		if (d_[static_cast<size_t>(tau)] < kThreshold) {
			while (tau + 1 < lag_max_ && d_[static_cast<size_t>(tau + 1)] < d_[static_cast<size_t>(tau)])
				++tau;
			best = tau;
			break;
		}
	}
	if (best < 0) {
		best = lag_min_;
		for (int tau = lag_min_ + 1; tau < lag_max_; ++tau)
			if (d_[static_cast<size_t>(tau)] < d_[static_cast<size_t>(best)])
				best = tau;
	}
	// Octave tracking (spec, risks): while voiced, a jump to about double or half the last period is
	// more often a missed dip than a real jump. Prefer the dip near the last period if it is nearly
	// as good.
	if (voiced_ && period_ > 0.0f) {
		const float prev = period_ / static_cast<float>(decim_);
		const float rel = static_cast<float>(best) / prev;
		if (rel > 1.6f || rel < 0.625f) {
			const int lo = std::max(lag_min_, static_cast<int>(prev * 0.85f));
			const int hi = std::min(lag_max_ - 1, static_cast<int>(prev * 1.15f) + 1);
			int alt = -1;
			for (int tau = lo; tau <= hi; ++tau)
				if (alt < 0 || d_[static_cast<size_t>(tau)] < d_[static_cast<size_t>(alt)])
					alt = tau;
			if (alt > 0 && d_[static_cast<size_t>(alt)] < 2.0f * d_[static_cast<size_t>(best)] + 0.05f)
				best = alt;
		}
	}
	aperiodicity_ = d_[static_cast<size_t>(best)];

	const bool loud = level_ > kMinLevel;
	if (voiced_)
		voiced_ = loud && aperiodicity_ < kVoicedOff;
	else
		voiced_ = loud && aperiodicity_ < kVoicedOn;
	if (!voiced_)
		return;

	// Refine at full rate around decim * tau, then parabolic interpolation
	const int center = best * decim_;
	const int lo = std::max(2, center - decim_);
	const int hi = center + decim_;
	int arg = center;
	float vmin = 0.0f;
	bool first = true;
	for (int lag = lo; lag <= hi; ++lag) {
		const float v = full_rate_diff(history, mask, pos, lag);
		if (first || v < vmin) {
			vmin = v;
			arg = lag;
			first = false;
		}
	}
	const float prev = full_rate_diff(history, mask, pos, arg - 1);
	const float cur = vmin;
	const float next = full_rate_diff(history, mask, pos, arg + 1);
	float frac = 0.0f;
	const float denom = prev - 2.0f * cur + next;
	if (denom > 1e-12f)
		frac = std::clamp(0.5f * (prev - next) / denom, -0.5f, 0.5f);
	period_ = static_cast<float>(arg) + frac;
}

} // namespace snp
