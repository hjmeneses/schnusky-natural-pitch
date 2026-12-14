#include "dynamics.hpp"

#include <algorithm>
#include <cmath>

namespace snp {

namespace {

float time_coef(double sample_rate, double ms)
{
	return static_cast<float>(std::exp(-1.0 / (sample_rate * ms * 0.001)));
}

} // namespace

void Compressor::prepare(double sample_rate)
{
	rms_coef_ = time_coef(sample_rate, 10.0);
	attack_coef_ = time_coef(sample_rate, 8.0);
	release_coef_ = time_coef(sample_rate, 140.0);
	reset();
}

void Compressor::reset()
{
	ms_ = 0.0f;
	reduction_db_ = 0.0f;
}

float Compressor::gain(float in, float threshold_db, float ratio, float knee_db, float makeup_db, float key)
{
	const float k = in * key;
	ms_ = k * k + (ms_ - k * k) * rms_coef_;
	const float level_db = 10.0f * std::log10(ms_ + 1e-12f);

	// Soft knee static curve: how many dB to take off at this level
	const float over = level_db - threshold_db;
	const float slope = 1.0f - 1.0f / ratio;
	float target = 0.0f;
	if (2.0f * over <= -knee_db)
		target = 0.0f;
	else if (2.0f * over >= knee_db)
		target = over * slope;
	else {
		const float t = over + knee_db * 0.5f;
		target = slope * t * t / (2.0f * knee_db);
	}

	const float coef = target > reduction_db_ ? attack_coef_ : release_coef_;
	reduction_db_ = target + (reduction_db_ - target) * coef;
	return std::pow(10.0f, (makeup_db - reduction_db_) / 20.0f);
}

void Limiter::prepare(double sample_rate, double lookahead_ms)
{
	lookahead_ = std::clamp(static_cast<int>(std::lround(sample_rate * lookahead_ms * 0.001)), 1, kMaxLookahead);
	release_coef_ = time_coef(sample_rate, 60.0);
	reset();
}

void Limiter::reset()
{
	delay_.fill(0.0f);
	required_.fill(1.0f);
	box_.fill(1.0f);
	pos_ = 0;
	box_pos_ = 0;
	box_sum_ = lookahead_;
	held_ = 1.0f;
}

float Limiter::process(float in, float ceiling, float &delayed_out)
{
	const int size = lookahead_ + 1;

	// Gain this sample needs, and the minimum over the last lookahead+1 samples
	const float peak = std::fabs(in);
	required_[pos_] = peak > ceiling ? ceiling / peak : 1.0f;
	float min_gain = 1.0f;
	for (int i = 0; i < size; ++i)
		min_gain = std::min(min_gain, required_[i]);

	// Instant attack, smooth release
	held_ = min_gain < held_ ? min_gain : min_gain + (held_ - min_gain) * release_coef_;

	// Box average over lookahead samples: reaches the held minimum exactly when the peak leaves the delay
	box_sum_ += held_ - box_[box_pos_];
	box_[box_pos_] = held_;
	box_pos_ = (box_pos_ + 1) % lookahead_;
	const float g = static_cast<float>(box_sum_ / lookahead_);

	// Delayed signal
	const int read = (pos_ + size - lookahead_) % size;
	delay_[pos_] = in;
	const float delayed = delay_[read];
	delayed_out = delayed;
	pos_ = (pos_ + 1) % size;

	// The box average can sit a hair above the need on the very first sample of a peak: hard clamp
	return std::clamp(delayed * g, -ceiling, ceiling);
}

} // namespace snp
