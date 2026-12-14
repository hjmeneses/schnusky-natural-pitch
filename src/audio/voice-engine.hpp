#pragma once

#include "biquad.hpp"
#include "dynamics.hpp"
#include "psola-shifter.hpp"
#include "saturator.hpp"
#include "smoothed-param.hpp"

#include <atomic>

namespace snp {

// Macro controls, 0..1 except where noted. Written by the UI thread, read by the audio thread.
struct VoiceParams {
	float depth = 0.35f;
	float naturalness = 0.90f;
	float warmth = 0.15f;
	float presence = 0.50f;

	// Advanced
	float shelf_hz = 160.0f;
	float presence_hz = 3500.0f;
	float comp_threshold_db = -22.0f;
	float ceiling_db = -1.0f;
	bool bypass_pitch = false;
	bool bypass_hpf = false;
	bool bypass_eq = false;
	bool bypass_saturation = false;
	bool bypass_compressor = false;
	bool bypass_limiter = false;
};

// What the macros turn into (pure functions, shared by the plugin and the tests)
float depth_to_shelf_db(float depth);
float depth_to_pitch_st(float depth);
float presence_to_bell_db(float presence);
float naturalness_to_ratio(float naturalness);

// TD-PSOLA pitch (Hito 2) followed by the Natural Depth chain (Hito 1): mono in, mono out, constant latency.
// prepare() is the only place that may be slow; process() never allocates, locks or does I/O.
class VoiceEngine {
public:
	void prepare(double sample_rate);
	void reset();

	// Any thread
	void set_params(const VoiceParams &p);

	// Audio thread
	float process(float in);
	void process(float *buf, int frames);

	double sample_rate() const { return sample_rate_; }
	int latency_samples() const;
	double latency_ms() const { return 1000.0 * latency_samples() / sample_rate_; }

	// Delay of the half-band pair, measured once in prepare() with an impulse
	int halfband_delay() const { return halfband_delay_; }

	// Pitch stage alone, in samples
	int pitch_latency() const { return psola_.latency(); }

	// Detected F0 in Hz, 0 when unvoiced (audio thread)
	float f0_hz() const { return psola_.detector().f0_hz(); }

	// How much of the output is the shifted signal right now, 0..1 (0 = dry: unvoiced or no shift)
	float pitch_wet() const { return psola_.wet(); }

	// Compressor gain reduction right now, in dB (audio thread)
	float gain_reduction_db() const { return compressor_.reduction_db(); }

	// Static EQ response (HPF + shelf + bell) the engine settles to for these parameters, in dB at f.
	// Built from the same biquads and clamps as process(), so the editor's curve is the real one.
	static double eq_response_db(const VoiceParams &p, double sample_rate, double f);

private:
	void refresh_coefs();
	float target_ratio() const;

	// Parameters crossing threads: plain atomics, read once per sub-block
	std::atomic<float> a_depth_{0.35f}, a_naturalness_{0.9f}, a_warmth_{0.15f}, a_presence_{0.5f};
	std::atomic<float> a_shelf_hz_{160.0f}, a_presence_hz_{3500.0f};
	std::atomic<float> a_threshold_{-22.0f}, a_ceiling_{-1.0f};
	std::atomic<unsigned> a_bypass_{0};

	double sample_rate_ = 48000.0;
	int halfband_delay_ = 0;
	int counter_ = 0;

	SmoothedParam shelf_db_, bell_db_, warmth_, ratio_, threshold_, ceiling_, makeup_db_;
	SmoothedParam shelf_hz_, bell_hz_;
	// Crossfades for the per-stage bypasses (1 = stage on)
	SmoothedParam on_hpf_, on_eq_, on_sat_, on_comp_, on_lim_;

	PsolaShifter psola_;
	Biquad hpf_, shelf_, bell_;
	Saturator saturator_;
	Compressor compressor_;
	Limiter limiter_;
};

} // namespace snp
