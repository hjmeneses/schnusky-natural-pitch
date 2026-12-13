#pragma once

#include <cmath>

namespace snp {

// One-pole smoother, advanced once per sample. Used for every control so moving a slider never clicks.
class SmoothedParam {
public:
	void prepare(double sample_rate, double time_ms)
	{
		coef_ = static_cast<float>(std::exp(-1.0 / (sample_rate * time_ms * 0.001)));
	}

	void reset(float value)
	{
		current_ = value;
		target_ = value;
	}

	void set_target(float value) { target_ = value; }

	float next()
	{
		current_ = target_ + (current_ - target_) * coef_;
		return current_;
	}

	// Advance n samples at once (used when coefficients are refreshed per sub-block)
	float advance(int n)
	{
		current_ = target_ + (current_ - target_) * std::pow(coef_, static_cast<float>(n));
		return current_;
	}

	float value() const { return current_; }
	float target() const { return target_; }

private:
	float coef_ = 0.0f;
	float current_ = 0.0f;
	float target_ = 0.0f;
};

} // namespace snp
