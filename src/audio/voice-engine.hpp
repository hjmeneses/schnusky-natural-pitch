#pragma once

#include "biquad.hpp"
#include "dynamics.hpp"
#include "psola-shifter.hpp"
#include "saturator.hpp"
#include "smoothed-param.hpp"
#include "stretch-shifter.hpp"
#include "voicing-detector.hpp"

#include <atomic>

namespace snp {

// Macro controls, 0..1 except where noted. Written by the UI thread, read by the audio thread.
struct VoiceParams {
	float depth = 0.35f;
	float resonance = 0.25f;
	float naturalness = 0.90f;
	float warmth = 0.15f;
	float presence = 0.50f;

	// Advanced
	float shelf_hz = 160.0f;
	float presence_hz = 3500.0f;
	float comp_threshold_db = -22.0f;
	float ceiling_db = -1.0f;
	float breath_reduction_db = 0.0f; // how much quieter breaths get (0 = off)
	float silence_gate_db = 0.0f;     // how much quieter silence gets (0 = off)
	bool creative =
		false; // pitch engine: false = PSOLA (natural, ~19 ms), true = Stretch (to -12 st, high latency)
	int creative_window = 0; // Stretch window: 0 = 80 ms (defined), 1 = 120 ms, 2 = 160 ms (wider)
	bool bypass_awareness = false;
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
float resonance_to_formant(float resonance);
// Pitch the engine applies for these parameters, in semitones (Creative stretches Depth to -12 st)
float pitch_st(const VoiceParams &p); // formant factor: 1 at 0 %, 0.85 (-15 %) at 100 %
// Pitch engine as one number: 0 = PSOLA, 1..kCreativeWindows = Stretch with that window
inline constexpr int kCreativeWindows = 3;
inline constexpr double kCreativeWindowMs[kCreativeWindows] = {80.0, 120.0, 160.0};
int pitch_mode(const VoiceParams &p);
float presence_to_bell_db(float presence);
float naturalness_to_ratio(float naturalness);

// How each kind of sound is treated (spec, Hito 3). Multipliers of the vowel settings: 1 = as a vowel.
// protection (Naturalness) scales them from "everything like a vowel" (0) to the full table (1).
struct SoundTreatment {
	bool pitch = true;     // pitch shift allowed
	float body = 1.0f;     // low shelf gain
	float presence = 1.0f; // presence boost (cuts are kept)
	float warmth = 1.0f;   // saturation drive
	float key = 1.0f;      // what the compressor detector hears
	float gain_db = 0.0f;  // extra gain (breath reduction, gate)
};
SoundTreatment sound_treatment(Sound s, float protection, float breath_reduction_db, float silence_gate_db);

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
	// Latency with a given pitch mode (pitch_mode()), for showing it before the change reaches the audio thread
	double latency_ms(int mode) const;

	// Delay of the half-band pair, measured once in prepare() with an impulse
	int halfband_delay() const { return halfband_delay_; }

	// Pitch stage alone, in samples (of the engine selected now)
	int pitch_latency() const;
	int mode() const { return a_mode_.load(std::memory_order_relaxed); }

	// Detected F0 in Hz, 0 when unvoiced (audio thread)
	float f0_hz() const { return psola_.detector().f0_hz(); }

	// How much of the output is the shifted signal right now, 0..1 (0 = dry: unvoiced or no shift)
	float pitch_wet() const { return psola_.wet(); }

	// Kind of sound the output is playing right now (audio thread)
	Sound sound() const { return sound_; }

	// Compressor gain reduction right now, in dB (audio thread)
	float gain_reduction_db() const { return compressor_.reduction_db(); }

	// Static EQ response (HPF + shelf + bell) the engine settles to for these parameters, in dB at f.
	// Built from the same biquads and clamps as process(), so the editor's curve is the real one.
	static double eq_response_db(const VoiceParams &p, double sample_rate, double f);

private:
	void refresh_coefs();
	float target_ratio() const;
	float target_formant() const;
	void apply_pitch_targets();

	// Parameters crossing threads: plain atomics, read once per sub-block
	std::atomic<float> a_depth_{0.35f}, a_resonance_{0.25f}, a_naturalness_{0.9f}, a_warmth_{0.15f},
		a_presence_{0.5f};
	std::atomic<float> a_shelf_hz_{160.0f}, a_presence_hz_{3500.0f};
	std::atomic<float> a_threshold_{-22.0f}, a_ceiling_{-1.0f};
	std::atomic<float> a_breath_db_{0.0f}, a_gate_db_{0.0f};
	std::atomic<unsigned> a_bypass_{0};
	std::atomic<int> a_mode_{0};

	double sample_rate_ = 48000.0;
	int halfband_delay_ = 0;
	int counter_ = 0;

	SmoothedParam shelf_db_, bell_db_, warmth_, ratio_, threshold_, ceiling_, makeup_db_;
	SmoothedParam shelf_hz_, bell_hz_;
	// Crossfades for the per-stage bypasses (1 = stage on)
	SmoothedParam on_hpf_, on_eq_, on_sat_, on_comp_, on_lim_;
	// Voice awareness: per-sound multipliers, crossfaded in a few ms
	SmoothedParam aw_body_, aw_presence_, aw_warmth_, aw_key_, aw_gain_;

	VoicingDetector voicing_;
	Sound sound_ = Sound::Silence;
	int aware_delay_ = 0; // input delay of the sample the chain is processing, minus the anticipation
	int pitch_delay_ = 0; // same for the pitch veto, which needs a longer fade

	PsolaShifter psola_;
	StretchShifter stretch_[kCreativeWindows];
	// Engine in use (pitch_mode), and the switch between engines: fade out, swap and reset, fade back in
	int mode_ = 0;
	int switch_pos_ = 0, switch_len_ = 480;
	bool switching_ = false;
	int stretch_aware_delay_[kCreativeWindows] = {};
	Biquad hpf_, shelf_, bell_;
	Saturator saturator_;
	Compressor compressor_;
	Limiter limiter_;
};

} // namespace snp
