#include "voice-engine.hpp"

#include <algorithm>
#include <cmath>

namespace snp {

namespace {

constexpr int kSubBlock = 16; // coefficients follow the smoothed values every 16 samples
constexpr double kLimiterLookaheadMs = 1.0;

enum Bypass : unsigned {
	kBypassHpf = 1u << 0,
	kBypassEq = 1u << 1,
	kBypassSat = 1u << 2,
	kBypassComp = 1u << 3,
	kBypassLim = 1u << 4,
	kBypassPitch = 1u << 5,
};

float lerp_table(const float *xs, const float *ys, int n, float x)
{
	if (x <= xs[0])
		return ys[0];
	for (int i = 1; i < n; ++i) {
		if (x <= xs[i]) {
			const float t = (x - xs[i - 1]) / (xs[i] - xs[i - 1]);
			return ys[i - 1] + t * (ys[i] - ys[i - 1]);
		}
	}
	return ys[n - 1];
}

float on(unsigned mask, unsigned bit)
{
	return (mask & bit) ? 0.0f : 1.0f;
}

constexpr double kHpfHz = 70.0;
constexpr double kHpfQ = 0.7071;

// Same clamps for the live filters and the editor's curve
void set_shelf(Biquad &b, double fs, double hz, double db)
{
	b.set_low_shelf(fs, std::clamp(hz, 60.0, 400.0), db, 0.8);
}

void set_bell(Biquad &b, double fs, double hz, double db)
{
	b.set_peak(fs, std::clamp(hz, 1500.0, std::min(8000.0, fs * 0.45)), 0.9, db);
}
} // namespace

// Spec 4.2: 0 % -> 0 dB, 35 % -> +3, 70 % -> +5, 100 % -> +6 (linear in dB)
float depth_to_shelf_db(float depth)
{
	static const float xs[] = {0.0f, 0.35f, 0.70f, 1.0f};
	static const float ys[] = {0.0f, 3.0f, 5.0f, 6.0f};
	return lerp_table(xs, ys, 4, std::clamp(depth, 0.0f, 1.0f));
}

// Spec 4.2: 0 / -1 / -2.5 / -4 semitones. Interpolated on the frequency ratio (logarithmic in
// semitones), which is what the ear follows.
float depth_to_pitch_st(float depth)
{
	static const float xs[] = {0.0f, 0.35f, 0.70f, 1.0f};
	static const float ratios[] = {1.0f, 0.943874f, 0.865537f, 0.793701f}; // 2^(st/12)
	const float r = lerp_table(xs, ratios, 4, std::clamp(depth, 0.0f, 1.0f));
	return 12.0f * std::log2(r);
}

// 0 % -> -3 dB, 50 % -> +1 dB, 100 % -> +5 dB around 3.5 kHz
float presence_to_bell_db(float presence)
{
	return -3.0f + 8.0f * std::clamp(presence, 0.0f, 1.0f);
}

// More naturalness = gentler compression: 100 % -> 2:1, 0 % -> 4:1
float naturalness_to_ratio(float naturalness)
{
	return 4.0f - 2.0f * std::clamp(naturalness, 0.0f, 1.0f);
}

void VoiceEngine::prepare(double sample_rate)
{
	sample_rate_ = sample_rate;

	for (SmoothedParam *p :
	     {&shelf_db_, &bell_db_, &warmth_, &ratio_, &threshold_, &ceiling_, &makeup_db_, &shelf_hz_, &bell_hz_})
		p->prepare(sample_rate, 30.0);
	for (SmoothedParam *p : {&on_hpf_, &on_eq_, &on_sat_, &on_comp_, &on_lim_})
		p->prepare(sample_rate, 10.0);

	psola_.prepare(sample_rate);
	saturator_.prepare();
	compressor_.prepare(sample_rate);
	limiter_.prepare(sample_rate, kLimiterLookaheadMs);

	// Measure the half-band pair's delay: where an impulse comes out strongest
	Saturator probe;
	probe.prepare();
	float best = 0.0f;
	halfband_delay_ = 0;
	for (int i = 0; i < 64; ++i) {
		const float y = std::fabs(probe.process(i == 0 ? 1.0f : 0.0f, 0.0f));
		if (y > best) {
			best = y;
			halfband_delay_ = i;
		}
	}

	reset();
}

void VoiceEngine::reset()
{
	psola_.set_ratio(target_ratio());
	psola_.reset();
	hpf_.reset();
	shelf_.reset();
	bell_.reset();
	saturator_.reset();
	compressor_.reset();
	limiter_.reset();

	// Jump straight to the targets: no fade in after a reset
	const float depth = a_depth_.load(), nat = a_naturalness_.load();
	const float threshold = a_threshold_.load();
	const float ratio = naturalness_to_ratio(nat);
	shelf_db_.reset(depth_to_shelf_db(depth));
	bell_db_.reset(presence_to_bell_db(a_presence_.load()));
	warmth_.reset(a_warmth_.load());
	ratio_.reset(ratio);
	threshold_.reset(threshold);
	makeup_db_.reset(-threshold * (1.0f - 1.0f / ratio) * 0.35f);
	ceiling_.reset(a_ceiling_.load());
	shelf_hz_.reset(a_shelf_hz_.load());
	bell_hz_.reset(a_presence_hz_.load());
	const unsigned b = a_bypass_.load();
	on_hpf_.reset(on(b, kBypassHpf));
	on_eq_.reset(on(b, kBypassEq));
	on_sat_.reset(on(b, kBypassSat));
	on_comp_.reset(on(b, kBypassComp));
	on_lim_.reset(on(b, kBypassLim));

	hpf_.set_highpass(sample_rate_, kHpfHz, kHpfQ);
	counter_ = 0;
	refresh_coefs();
}

void VoiceEngine::set_params(const VoiceParams &p)
{
	a_depth_.store(p.depth);
	a_naturalness_.store(p.naturalness);
	a_warmth_.store(p.warmth);
	a_presence_.store(p.presence);
	a_shelf_hz_.store(p.shelf_hz);
	a_presence_hz_.store(p.presence_hz);
	a_threshold_.store(p.comp_threshold_db);
	a_ceiling_.store(p.ceiling_db);
	unsigned b = 0;
	b |= p.bypass_hpf ? kBypassHpf : 0u;
	b |= p.bypass_eq ? kBypassEq : 0u;
	b |= p.bypass_saturation ? kBypassSat : 0u;
	b |= p.bypass_compressor ? kBypassComp : 0u;
	b |= p.bypass_limiter ? kBypassLim : 0u;
	b |= p.bypass_pitch ? kBypassPitch : 0u;
	a_bypass_.store(b);
}

int VoiceEngine::latency_samples() const
{
	return psola_.latency() + halfband_delay_ + limiter_.latency();
}

float VoiceEngine::target_ratio() const
{
	if (a_bypass_.load(std::memory_order_relaxed) & kBypassPitch)
		return 1.0f;
	return std::exp2(depth_to_pitch_st(a_depth_.load(std::memory_order_relaxed)) / 12.0f);
}

void VoiceEngine::refresh_coefs()
{
	// Targets from the atomics, once per sub-block
	const float nat = a_naturalness_.load(std::memory_order_relaxed);
	const float threshold = a_threshold_.load(std::memory_order_relaxed);
	const float ratio = naturalness_to_ratio(nat);
	shelf_db_.set_target(depth_to_shelf_db(a_depth_.load(std::memory_order_relaxed)));
	bell_db_.set_target(presence_to_bell_db(a_presence_.load(std::memory_order_relaxed)));
	warmth_.set_target(a_warmth_.load(std::memory_order_relaxed));
	ratio_.set_target(ratio);
	threshold_.set_target(threshold);
	makeup_db_.set_target(-threshold * (1.0f - 1.0f / ratio) * 0.35f);
	ceiling_.set_target(a_ceiling_.load(std::memory_order_relaxed));
	shelf_hz_.set_target(a_shelf_hz_.load(std::memory_order_relaxed));
	bell_hz_.set_target(a_presence_hz_.load(std::memory_order_relaxed));
	const unsigned b = a_bypass_.load(std::memory_order_relaxed);
	on_hpf_.set_target(on(b, kBypassHpf));
	on_eq_.set_target(on(b, kBypassEq));
	on_sat_.set_target(on(b, kBypassSat));
	on_comp_.set_target(on(b, kBypassComp));
	on_lim_.set_target(on(b, kBypassLim));
	psola_.set_ratio(target_ratio());

	// EQ coefficients follow the smoothed values (they are advanced per sample in process)
	set_shelf(shelf_, sample_rate_, shelf_hz_.value(), shelf_db_.value());
	set_bell(bell_, sample_rate_, bell_hz_.value(), bell_db_.value());
}

double VoiceEngine::eq_response_db(const VoiceParams &p, double sample_rate, double f)
{
	double mag = 1.0;
	if (!p.bypass_hpf) {
		Biquad hpf;
		hpf.set_highpass(sample_rate, kHpfHz, kHpfQ);
		mag *= hpf.magnitude(sample_rate, f);
	}
	if (!p.bypass_eq) {
		Biquad shelf, bell;
		set_shelf(shelf, sample_rate, p.shelf_hz, depth_to_shelf_db(p.depth));
		set_bell(bell, sample_rate, p.presence_hz, presence_to_bell_db(p.presence));
		mag *= shelf.magnitude(sample_rate, f) * bell.magnitude(sample_rate, f);
	}
	return 20.0 * std::log10(std::max(mag, 1e-12));
}

float VoiceEngine::process(float in)
{
	if (counter_ == 0)
		refresh_coefs();
	counter_ = (counter_ + 1) % kSubBlock;

	// Smoothers advance per sample
	shelf_db_.next();
	bell_db_.next();
	shelf_hz_.next();
	bell_hz_.next();
	const float warmth = warmth_.next();
	const float ratio = ratio_.next();
	const float threshold = threshold_.next();
	const float makeup = makeup_db_.next();
	const float ceiling_db = ceiling_.next();
	const float k_hpf = on_hpf_.next(), k_eq = on_eq_.next(), k_sat = on_sat_.next();
	const float k_comp = on_comp_.next(), k_lim = on_lim_.next();

	float x = psola_.process(in);

	const float hp = hpf_.process(x);
	x += k_hpf * (hp - x);

	const float eq = bell_.process(shelf_.process(x));
	x += k_eq * (eq - x);

	x = saturator_.process(x, warmth * k_sat);

	const float g = compressor_.gain(x, threshold, ratio, 6.0f, makeup);
	x *= 1.0f + k_comp * (g - 1.0f);

	float delayed = 0.0f;
	const float limited = limiter_.process(x, std::pow(10.0f, ceiling_db / 20.0f), delayed);
	x = delayed + k_lim * (limited - delayed);

	// Never hand NaN/Inf or denormals to OBS
	if (!std::isfinite(x)) {
		reset();
		return 0.0f;
	}
	if (std::fabs(x) < 1e-20f)
		x = 0.0f;
	return x;
}

void VoiceEngine::process(float *buf, int frames)
{
	for (int i = 0; i < frames; ++i)
		buf[i] = process(buf[i]);
}

} // namespace snp
