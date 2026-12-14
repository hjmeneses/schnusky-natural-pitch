#include "stretch-shifter.hpp"

#include <signalsmith-stretch/signalsmith-stretch.h>

#include <cmath>

namespace snp {

namespace {

// Block and hop for a speaking voice: 80 ms holds about 7 periods of a 90 Hz voice (enough to resolve its
// harmonics for -12 st), 20 ms hops. The library's default (120 / 30 ms) costs ~50 ms more latency for no
// audible gain on speech.
constexpr double kBlockSeconds = 0.08;
constexpr double kIntervalSeconds = 0.02;

} // namespace

struct StretchShifter::Impl {
	// Fixed seed: the same input always gives the same output (tests, A/B renders)
	signalsmith::stretch::SignalsmithStretch<float> stretch{12345};
};

StretchShifter::StretchShifter() : impl_(std::make_unique<Impl>()) {}

StretchShifter::~StretchShifter() = default;

void StretchShifter::prepare(double sample_rate)
{
	sample_rate_ = sample_rate;
	auto &s = impl_->stretch;
	// Split computation spreads each block's FFT work over the hop, so no single sample pays for a whole
	// block (OBS hands the filter small buffers); it adds one hop of latency.
	s.configure(1, static_cast<int>(std::lround(sample_rate * kBlockSeconds)),
		    static_cast<int>(std::lround(sample_rate * kIntervalSeconds)), true);
	latency_ = s.inputLatency() + s.outputLatency();
	reset();
}

void StretchShifter::reset()
{
	auto &s = impl_->stretch;
	s.reset();
	s.setTransposeSemitones(semitones_);
	s.setFormantFactor(formant_, true);
	s.setFormantBase(f0_ / static_cast<float>(sample_rate_));
}

void StretchShifter::set_semitones(float semitones)
{
	if (semitones == semitones_)
		return;
	semitones_ = semitones;
	impl_->stretch.setTransposeSemitones(semitones);
}

void StretchShifter::set_formant(float factor)
{
	if (factor == formant_)
		return;
	formant_ = factor;
	impl_->stretch.setFormantFactor(factor, true);
}

void StretchShifter::set_f0(float hz)
{
	// Only a real change: the analysis uses it as a rough guide, jitter would not help
	if (std::fabs(hz - f0_) < 2.0f)
		return;
	f0_ = hz;
	// The library takes frequencies as a fraction of the sample rate, not in Hz
	impl_->stretch.setFormantBase(hz / static_cast<float>(sample_rate_));
}

float StretchShifter::process(float in)
{
	float out = 0.0f;
	const float *inputs[1] = {&in};
	float *outputs[1] = {&out};
	impl_->stretch.process(inputs, 1, outputs, 1);
	return out;
}

} // namespace snp
