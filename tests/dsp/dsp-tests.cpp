// Offline DSP tests for Natural Depth (Hito 1). No OBS, no framework: each check prints and counts.

#include "../../src/audio/presets.hpp"
#include "../../src/audio/voice-engine.hpp"
#include "../../src/ui/editor/telemetry-buffer.hpp"

#include <cmath>
#include <cstdio>
#include <numbers>
#include <random>
#include <thread>
#include <vector>

namespace {

int failures = 0;

void check(bool ok, const char *what, double value)
{
	std::printf("[%s] %-58s %.4f\n", ok ? " OK " : "FAIL", what, value);
	if (!ok)
		++failures;
}

double db(double x)
{
	return 20.0 * std::log10(x + 1e-30);
}

// RMS gain of a sine through the half-band pair, after settling
double halfband_gain(double fs, double f)
{
	snp::Saturator s;
	s.prepare();
	const int n = int(fs * 0.25);
	double in2 = 0, out2 = 0;
	for (int i = 0; i < n; ++i) {
		const float x = float(0.5 * std::sin(2 * std::numbers::pi * f * i / fs));
		const float y = s.process(x, 0.0f);
		if (i > n / 2) {
			in2 += double(x) * x;
			out2 += double(y) * y;
		}
	}
	return std::sqrt(out2 / in2);
}

// Energy that leaks to the image band: sine at f upsampled, take the 2x stream, measure
// the component at fs - f (2x-rate units) with a Goertzel.
double halfband_image_db(double fs, double f)
{
	snp::HalfBand hb;
	hb.set_coefs(snp::HalfBand::design(0.04));
	const int n = 1 << 15;
	std::vector<double> up(2 * n);
	for (int i = 0; i < n; ++i) {
		float a, b;
		hb.upsample(float(std::sin(2 * std::numbers::pi * f * i / fs)), a, b);
		up[2 * i] = a;
		up[2 * i + 1] = b;
	}
	auto goertzel = [&](double freq) {
		const double w = 2 * std::numbers::pi * freq / (2 * fs);
		double s1 = 0, s2 = 0;
		const int start = n; // skip the transient
		for (int i = start; i < 2 * n; ++i) {
			const double s = up[i] + 2 * std::cos(w) * s1 - s2;
			s2 = s1;
			s1 = s;
		}
		return std::sqrt(s1 * s1 + s2 * s2 - 2 * std::cos(w) * s1 * s2);
	};
	return db(goertzel(fs - f) / goertzel(f));
}

} // namespace

int main()
{
	const double fs = 48000.0;

	std::puts("-- Biquads");
	{
		snp::Biquad hp;
		hp.set_highpass(fs, 70.0, 0.7071);
		check(std::fabs(db(hp.magnitude(fs, 70.0)) + 3.01) < 0.05, "HPF 70 Hz: -3 dB at cutoff",
		      db(hp.magnitude(fs, 70.0)));
		check(db(hp.magnitude(fs, 20.0)) < -20.0, "HPF 70 Hz: < -20 dB at 20 Hz", db(hp.magnitude(fs, 20.0)));
		check(std::fabs(db(hp.magnitude(fs, 1000.0))) < 0.05, "HPF 70 Hz: flat at 1 kHz",
		      db(hp.magnitude(fs, 1000.0)));

		snp::Biquad sh;
		sh.set_low_shelf(fs, 160.0, 5.0, 0.8);
		check(std::fabs(db(sh.magnitude(fs, 30.0)) - 5.0) < 0.3, "Low shelf +5 dB: +5 at 30 Hz",
		      db(sh.magnitude(fs, 30.0)));
		check(std::fabs(db(sh.magnitude(fs, 160.0)) - 2.5) < 0.3, "Low shelf +5 dB: half gain at f0",
		      db(sh.magnitude(fs, 160.0)));
		check(std::fabs(db(sh.magnitude(fs, 3000.0))) < 0.2, "Low shelf +5 dB: flat at 3 kHz",
		      db(sh.magnitude(fs, 3000.0)));

		snp::Biquad pk;
		pk.set_peak(fs, 3500.0, 0.9, 4.0);
		check(std::fabs(db(pk.magnitude(fs, 3500.0)) - 4.0) < 0.05, "Bell +4 dB at 3.5 kHz",
		      db(pk.magnitude(fs, 3500.0)));
	}

	std::puts("-- Macro mapping (spec 4.2)");
	check(std::fabs(snp::depth_to_shelf_db(0.35f) - 3.0f) < 1e-4, "Depth 35 % -> +3 dB shelf",
	      snp::depth_to_shelf_db(0.35f));
	check(std::fabs(snp::depth_to_shelf_db(1.0f) - 6.0f) < 1e-4, "Depth 100 % -> +6 dB shelf",
	      snp::depth_to_shelf_db(1.0f));
	check(std::fabs(snp::depth_to_pitch_st(0.70f) + 2.5f) < 1e-3, "Depth 70 % -> -2.5 st",
	      snp::depth_to_pitch_st(0.70f));
	check(std::fabs(snp::depth_to_pitch_st(1.0f) + 4.0f) < 1e-3, "Depth 100 % -> -4 st",
	      snp::depth_to_pitch_st(1.0f));

	std::puts("-- Half-band 2x oversampling");
	{
		const auto c = snp::HalfBand::design(0.04);
		bool sane = true;
		for (double v : c)
			sane = sane && v > 0.0 && v < 1.0;
		check(sane, "Coefficients inside (0, 1)", c[0]);
		check(std::fabs(db(halfband_gain(fs, 100.0))) < 0.01, "Up+down flat at 100 Hz (dB)",
		      db(halfband_gain(fs, 100.0)));
		check(std::fabs(db(halfband_gain(fs, 5000.0))) < 0.01, "Up+down flat at 5 kHz (dB)",
		      db(halfband_gain(fs, 5000.0)));
		check(std::fabs(db(halfband_gain(fs, 18000.0))) < 0.1, "Up+down flat at 18 kHz (dB)",
		      db(halfband_gain(fs, 18000.0)));
		check(halfband_image_db(fs, 3000.0) < -60.0, "Image of 3 kHz below -60 dB",
		      halfband_image_db(fs, 3000.0));
		check(halfband_image_db(fs, 15000.0) < -60.0, "Image of 15 kHz below -60 dB",
		      halfband_image_db(fs, 15000.0));
	}

	std::puts("-- Latency (spec: <= 2 ms)");
	for (double rate : {44100.0, 48000.0}) {
		snp::VoiceEngine e;
		snp::VoiceParams p = snp::preset_params(snp::Preset::Natural);
		p.bypass_hpf = p.bypass_eq = p.bypass_saturation = p.bypass_compressor = true;
		e.set_params(p);
		e.prepare(rate);
		// Impulse below the limiter ceiling: the output peak is where the engine says
		int at = -1;
		float best = 0;
		for (int i = 0; i < 1000; ++i) {
			const float y = std::fabs(e.process(i == 0 ? 0.5f : 0.0f));
			if (y > best) {
				best = y;
				at = i;
			}
		}
		char label[96];
		std::snprintf(label, sizeof label, "%.1f kHz: measured impulse delay = reported", rate / 1000);
		check(at == e.latency_samples(), label, at);
		std::snprintf(label, sizeof label, "%.1f kHz: latency <= 2 ms", rate / 1000);
		check(e.latency_ms() <= 2.0, label, e.latency_ms());
	}

	std::puts("-- Limiter");
	{
		snp::Limiter lim;
		lim.prepare(fs, 1.0);
		const float ceiling = std::pow(10.0f, -1.0f / 20.0f);
		float peak = 0, d;
		std::mt19937 rng(1);
		std::uniform_real_distribution<float> u(-2.0f, 2.0f);
		for (int i = 0; i < 48000; ++i)
			peak = std::max(peak, std::fabs(lim.process(u(rng), ceiling, d)));
		check(peak <= ceiling + 1e-6f, "Noise at +6 dBFS never passes -1 dBFS", db(peak));

		// A lone spike comes out on the ceiling, and the samples around it are pulled down smoothly
		lim.reset();
		float at_spike = 0;
		for (int i = 0; i < 400; ++i) {
			const float x = (i == 100) ? 1.8f : 0.1f * std::sin(i * 0.05f);
			const float y = lim.process(x, ceiling, d);
			if (i == 100 + lim.latency())
				at_spike = std::fabs(y);
		}
		check(at_spike <= ceiling + 1e-5f && at_spike > ceiling * 0.97f, "Lone 1.8 spike lands on the ceiling",
		      db(at_spike));
	}

	std::puts("-- No clicks: sweeping every control on a 200 Hz tone");
	{
		snp::VoiceEngine e;
		snp::VoiceParams p = snp::preset_params(snp::Preset::Natural);
		e.set_params(p);
		e.prepare(fs);
		float prev = 0, max_step = 0, max_ref_step = 0;
		const int n = int(fs * 4);
		for (int i = 0; i < n; ++i) {
			// Jump controls abruptly every 0.25 s (worst case for zipper noise)
			if (i % 12000 == 0) {
				const int k = i / 12000;
				p.depth = (k % 2) ? 1.0f : 0.0f;
				p.warmth = (k % 3 == 0) ? 1.0f : 0.0f;
				p.presence = (k % 2) ? 0.0f : 1.0f;
				p.naturalness = (k % 4 < 2) ? 0.0f : 1.0f;
				p.bypass_eq = (k % 5 == 1);
				p.bypass_compressor = (k % 5 == 2);
				p.bypass_limiter = (k % 5 == 3);
				e.set_params(p);
			}
			const float x = 0.3f * float(std::sin(2 * std::numbers::pi * 200.0 * i / fs));
			const float y = e.process(x);
			if (i > 4800) {
				max_step = std::max(max_step, std::fabs(y - prev));
			}
			prev = y;
		}
		// Reference: the steepest step of the tone itself at the highest gain we allow (~+18 dB total)
		max_ref_step = 0.3f * float(2 * std::numbers::pi * 200.0 / fs) * 8.0f;
		check(max_step < max_ref_step, "Largest sample step stays below 8x the tone's own", max_step);
	}

	std::puts("-- Stability: 60 s of noise, silence and bursts");
	{
		snp::VoiceEngine e;
		e.set_params(snp::preset_params(snp::Preset::DarkVoice));
		e.prepare(fs);
		std::mt19937 rng(7);
		std::normal_distribution<float> nd(0.0f, 0.2f);
		bool finite = true;
		int denormals = 0;
		float peak = 0;
		for (int i = 0; i < int(fs * 60); ++i) {
			const int sec = i / int(fs);
			float x = 0;
			if (sec % 3 == 0)
				x = nd(rng);
			else if (sec % 3 == 1)
				x = 0.0f;
			else
				x = (i % 4800 < 200) ? 1.5f * nd(rng) : 1e-30f; // bursts over tiny values
			const float y = e.process(x);
			finite = finite && std::isfinite(y);
			if (y != 0.0f && std::fabs(y) < 1.1754944e-38f)
				++denormals;
			peak = std::max(peak, std::fabs(y));
		}
		check(finite, "No NaN / Inf", 0);
		check(denormals == 0, "No denormals in the output", denormals);
		check(peak <= std::pow(10.0f, -1.0f / 20.0f) + 1e-6f, "Output peak under the -1 dBFS ceiling",
		      db(peak));
	}

	std::puts("-- Editor: EQ curve = the engine's filters");
	{
		snp::VoiceParams p = snp::preset_params(snp::Preset::Cinematic);
		const double at30 = snp::VoiceEngine::eq_response_db(p, fs, 30.0);
		const double at1k = snp::VoiceEngine::eq_response_db(p, fs, 1000.0);
		const double at35 = snp::VoiceEngine::eq_response_db(p, fs, 3500.0);
		check(at30 < -5.0, "Curve: subsonic HPF shows at 30 Hz", at30);
		check(std::fabs(at1k) < 1.0, "Curve: ~flat at 1 kHz", at1k);
		check(std::fabs(at35 - snp::presence_to_bell_db(p.presence)) < 0.5, "Curve: presence bell at 3.5 kHz",
		      at35);
		p.bypass_hpf = p.bypass_eq = true;
		check(std::fabs(snp::VoiceEngine::eq_response_db(p, fs, 100.0)) < 1e-9, "Curve: bypassed = 0 dB",
		      snp::VoiceEngine::eq_response_db(p, fs, 100.0));

		// The engine itself, fed a 1 kHz sine with dynamics/saturation off, matches the curve
		snp::VoiceParams q = snp::preset_params(snp::Preset::Cinematic);
		q.bypass_saturation = q.bypass_compressor = q.bypass_limiter = true;
		snp::VoiceEngine e;
		e.set_params(q);
		e.prepare(fs);
		double in2 = 0, out2 = 0;
		for (int i = 0; i < int(fs); ++i) {
			const float x = 0.1f * float(std::sin(2 * std::numbers::pi * 250.0 * i / fs));
			const float y = e.process(x);
			if (i > int(fs / 2)) {
				in2 += double(x) * x;
				out2 += double(y) * y;
			}
		}
		const double measured = 10.0 * std::log10(out2 / in2);
		const double curve = snp::VoiceEngine::eq_response_db(q, fs, 250.0);
		check(std::fabs(measured - curve) < 0.3, "Engine at 250 Hz matches the drawn curve (dB diff)",
		      measured - curve);
	}

	std::puts("-- Editor: telemetry SPSC buffer");
	{
		snp::TelemetryBuffer buf;
		snp::TelemetryRecord r;
		check(!buf.pop(r), "Empty buffer pops nothing", 0);
		int pushed = 0;
		for (int i = 0; i < 200; ++i)
			pushed += buf.push(snp::TelemetryRecord{float(i), 0, 0, 0, 0}) ? 1 : 0;
		check(pushed == int(snp::TelemetryBuffer::kCapacity), "Full buffer drops instead of blocking", pushed);
		buf.pop(r);
		check(r.in_peak == 0.0f, "FIFO order", r.in_peak);
		while (buf.pop(r)) {
		}

		// Two threads: every record arrives once, in order
		constexpr int kN = 200000;
		std::thread producer([&] {
			for (int i = 0; i < kN;) {
				if (buf.push(snp::TelemetryRecord{float(i), 0, 0, 0, 0}))
					++i;
			}
		});
		int expected = 0;
		bool ordered = true;
		while (expected < kN) {
			if (buf.pop(r)) {
				ordered = ordered && int(r.in_peak) == expected;
				++expected;
			}
		}
		producer.join();
		check(ordered, "200k records across threads, none lost or reordered", expected);

		snp::TelemetryAccumulator acc;
		for (int i = 0; i < 1024; ++i)
			acc.add(0.5f * (i % 2 ? 1.0f : -1.0f), 0.25f);
		acc.flush(buf, 3.0f);
		buf.pop(r);
		check(std::fabs(r.in_rms - 0.5f) < 1e-6f && std::fabs(r.out_peak - 0.25f) < 1e-6f &&
			      r.gain_reduction_db == 3.0f,
		      "Accumulator: RMS, peak and GR of a block", r.in_rms);
	}

	std::printf("\n%s (%d failure%s)\n", failures ? "FAILED" : "ALL PASSED", failures, failures == 1 ? "" : "s");
	return failures ? 1 : 0;
}
