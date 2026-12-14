// Offline DSP tests for Natural Depth (Hito 1), the pitch engine (Hito 2) and voice awareness (Hito 3). No OBS, no framework: each check prints and counts.

#include "../../src/audio/presets.hpp"
#include "../../src/audio/voice-engine.hpp"
#include "../../src/ui/editor/formant-analyzer.hpp"
#include "../../src/ui/editor/telemetry-buffer.hpp"

#include <algorithm>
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

// Synthetic vowel: glottal pulses (with a little tilt) through three formant resonators.
// f0 may glide linearly from f0 to f0_end over the signal.
std::vector<float> synth_vowel(double fs, double f0, double f0_end, double seconds, double f1 = 700.0,
			       double f2 = 1200.0, double f3 = 2600.0)
{
	const int n = int(fs * seconds);
	std::vector<float> out(n);
	struct Res {
		double a1, a2, y1 = 0, y2 = 0;
	};
	auto make = [&](double f, double bw) {
		const double r = std::exp(-std::numbers::pi * bw / fs);
		return Res{2 * r * std::cos(2 * std::numbers::pi * f / fs), -r * r};
	};
	Res res[3] = {make(f1, 90), make(f2, 110), make(f3, 160)};
	double phase = 0, tilt = 0;
	for (int i = 0; i < n; ++i) {
		const double f = f0 + (f0_end - f0) * i / n;
		phase += f / fs;
		double x = 0;
		if (phase >= 1.0) {
			phase -= 1.0;
			x = 1.0;
		}
		tilt = x + 0.9 * tilt;
		double s = 0;
		for (Res &r : res) {
			const double y = tilt + r.a1 * r.y1 + r.a2 * r.y2;
			r.y2 = r.y1;
			r.y1 = y;
			s += y;
		}
		out[i] = float(s);
	}
	// Normalize to a -12 dBFS peak
	float peak = 0;
	for (float v : out)
		peak = std::max(peak, std::fabs(v));
	for (float &v : out)
		v *= 0.25f / peak;
	return out;
}

// Median F0 (Hz) that the YIN detector reports over a signal, skipping the first `skip` seconds.
// voiced_share gets the fraction of estimates that were voiced.
double median_f0(const std::vector<float> &x, double fs, double skip, double *voiced_share = nullptr)
{
	snp::PitchDetectorYin yin;
	yin.prepare(fs, 70.0, 400.0);
	std::vector<float> ring(8192, 0.0f);
	std::vector<double> f0s;
	int estimates = 0;
	for (size_t i = 0; i < x.size(); ++i) {
		ring[i & 8191] = x[i];
		if (yin.push(x[i], ring.data(), 8191, (long long)i) && i > fs * skip) {
			++estimates;
			if (yin.voiced())
				f0s.push_back(yin.f0_hz());
		}
	}
	if (voiced_share)
		*voiced_share = estimates ? double(f0s.size()) / estimates : 0.0;
	if (f0s.empty())
		return 0.0;
	std::sort(f0s.begin(), f0s.end());
	return f0s[f0s.size() / 2];
}

// Formant peak (Hz) of an LPC envelope inside [lo, hi]. The signal is decimated to 8 kHz first (box
// average of 6 at 48 kHz), then order-10 LPC by autocorrelation + Levinson.
double formant_peak(const std::vector<float> &x, double fs, size_t from, size_t len, double lo, double hi)
{
	const int dec = int(fs / 8000.0);
	const double fd = fs / dec;
	std::vector<double> d;
	for (size_t i = from; i + dec <= from + len; i += size_t(dec)) {
		double s = 0;
		for (int k = 0; k < dec; ++k)
			s += x[i + size_t(k)];
		d.push_back(s / dec);
	}
	for (size_t i = d.size() - 1; i > 0; --i) // pre-emphasis
		d[i] -= 0.9 * d[i - 1];
	for (size_t i = 0; i < d.size(); ++i)
		d[i] *= 0.54 - 0.46 * std::cos(2 * std::numbers::pi * double(i) / double(d.size() - 1));
	constexpr int p = 10;
	double r[p + 1] = {};
	for (int k = 0; k <= p; ++k)
		for (size_t i = size_t(k); i < d.size(); ++i)
			r[k] += d[i] * d[i - size_t(k)];
	double a[p + 1] = {1.0}, tmp[p + 1];
	double err = r[0];
	for (int i = 1; i <= p; ++i) {
		double acc = r[i];
		for (int j = 1; j < i; ++j)
			acc += a[j] * r[i - j];
		const double k = -acc / err;
		std::copy(a, a + p + 1, tmp);
		for (int j = 1; j < i; ++j)
			a[j] = tmp[j] + k * tmp[i - j];
		a[i] = k;
		err *= 1 - k * k;
	}
	double best_f = lo, best = -1;
	for (double f = lo; f <= hi; f += 2) {
		const double w = 2 * std::numbers::pi * f / fd;
		double re = 0, im = 0;
		for (int k = 0; k <= p; ++k) {
			re += a[k] * std::cos(w * k);
			im -= a[k] * std::sin(w * k);
		}
		const double g = 1.0 / (re * re + im * im);
		if (g > best) {
			best = g;
			best_f = f;
		}
	}
	return best_f;
}

std::vector<float> run_shifter(const std::vector<float> &x, double fs, float ratio, int *latency = nullptr,
			       float formant = 1.0f)
{
	snp::PsolaShifter sh;
	sh.prepare(fs);
	sh.set_ratio(ratio);
	sh.set_formant(formant);
	sh.reset();
	std::vector<float> y(x.size());
	for (size_t i = 0; i < x.size(); ++i)
		y[i] = sh.process(x[i]);
	if (latency)
		*latency = sh.latency();
	return y;
}

// Band-limited noise (two high-pass and two low-pass biquads) at a given RMS
std::vector<float> band_noise(double fs, double seconds, double lo, double hi, double rms, unsigned seed)
{
	std::mt19937 rng(seed);
	std::normal_distribution<float> nd(0.0f, 1.0f);
	snp::Biquad h1, h2, l1, l2;
	h1.set_highpass(fs, lo, 0.7071);
	h2.set_highpass(fs, lo, 0.7071);
	l1.set_lowpass(fs, std::min(hi, fs * 0.45), 0.7071);
	l2.set_lowpass(fs, std::min(hi, fs * 0.45), 0.7071);
	std::vector<float> out(size_t(fs * seconds));
	double sum = 0;
	for (float &v : out) {
		v = l2.process(l1.process(h2.process(h1.process(nd(rng)))));
		sum += double(v) * v;
	}
	const float g = float(rms / std::sqrt(sum / double(out.size()) + 1e-30));
	for (float &v : out)
		v *= g;
	return out;
}

std::vector<float> concat(std::initializer_list<std::vector<float>> parts)
{
	std::vector<float> out;
	for (const auto &p : parts)
		out.insert(out.end(), p.begin(), p.end());
	return out;
}

// Class the detector gives each sample (as soon as it is decided)
std::vector<snp::Sound> classify_all(const std::vector<float> &x, double fs)
{
	snp::VoicingDetector det;
	det.prepare(fs);
	snp::PitchDetectorYin yin;
	yin.prepare(fs, 70.0, 400.0);
	std::vector<float> ring(8192, 0.0f);
	std::vector<snp::Sound> cls(x.size(), snp::Sound::Silence);
	const int d = det.min_delay();
	for (size_t i = 0; i < x.size(); ++i) {
		ring[i & 8191] = x[i];
		yin.push(x[i], ring.data(), 8191, (long long)i);
		det.push(x[i], yin.voiced());
		if (i >= size_t(d))
			cls[i - size_t(d)] = det.at(d);
	}
	return cls;
}

double share(const std::vector<snp::Sound> &cls, double fs, double from_s, double to_s,
	     std::initializer_list<snp::Sound> want)
{
	const size_t a = size_t(from_s * fs), b = std::min(cls.size(), size_t(to_s * fs));
	size_t hit = 0;
	for (size_t i = a; i < b; ++i)
		hit += std::find(want.begin(), want.end(), cls[i]) != want.end() ? 1 : 0;
	return b > a ? double(hit) / double(b - a) : 0.0;
}

std::vector<float> run_engine(const std::vector<float> &x, double fs, const snp::VoiceParams &p)
{
	snp::VoiceEngine e;
	e.set_params(p);
	e.prepare(fs);
	std::vector<float> y(x);
	e.process(y.data(), int(y.size()));
	return y;
}

double rms_range(const std::vector<float> &x, size_t a, size_t b)
{
	double s = 0;
	for (size_t i = a; i < b; ++i)
		s += double(x[i]) * x[i];
	return std::sqrt(s / double(std::max<size_t>(1, b - a)));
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

	std::puts("-- Latency (spec: Natural Depth <= 2 ms, with pitch <= 30 ms at 48 kHz)");
	for (double rate : {44100.0, 48000.0}) {
		snp::VoiceEngine e;
		snp::VoiceParams p = snp::preset_params(snp::Preset::Natural);
		p.bypass_hpf = p.bypass_eq = p.bypass_saturation = p.bypass_compressor = true;
		e.set_params(p);
		e.prepare(rate);
		// Impulse below the limiter ceiling: the output peak is where the engine says
		int at = -1;
		float best = 0;
		for (int i = 0; i < 3000; ++i) {
			const float y = std::fabs(e.process(i == 0 ? 0.5f : 0.0f));
			if (y > best) {
				best = y;
				at = i;
			}
		}
		char label[96];
		std::snprintf(label, sizeof label, "%.1f kHz: measured impulse delay = reported", rate / 1000);
		check(at == e.latency_samples(), label, at);
		const double depth_ms = 1000.0 * (e.latency_samples() - e.pitch_latency()) / rate;
		std::snprintf(label, sizeof label, "%.1f kHz: Natural Depth part <= 2 ms", rate / 1000);
		check(depth_ms <= 2.0, label, depth_ms);
		std::snprintf(label, sizeof label, "%.1f kHz: total with pitch (F0 min 70 Hz) <= 30 ms", rate / 1000);
		check(e.latency_ms() <= 30.0, label, e.latency_ms());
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

	std::puts("-- Pitch detector (YIN)");
	for (double rate : {44100.0, 48000.0}) {
		for (double f : {80.0, 120.0, 200.0, 300.0}) {
			std::vector<float> s(static_cast<size_t>(rate));
			for (size_t i = 0; i < s.size(); ++i)
				s[i] = 0.3f * float(std::sin(2 * std::numbers::pi * f * double(i) / rate));
			const double got = median_f0(s, rate, 0.1);
			char label[96];
			std::snprintf(label, sizeof label, "%.1f kHz: sine %.0f Hz within 0.3 %%", rate / 1000, f);
			check(std::fabs(got / f - 1.0) < 0.003, label, got);
		}
	}
	for (double f : {90.0, 130.0, 200.0}) {
		const auto v = synth_vowel(fs, f, f, 1.0);
		const double got = median_f0(v, fs, 0.1);
		char label[96];
		std::snprintf(label, sizeof label, "Synthetic vowel %.0f Hz within 0.5 %%", f);
		check(std::fabs(got / f - 1.0) < 0.005, label, got);
	}
	{
		std::mt19937 rng(3);
		std::normal_distribution<float> nd(0.0f, 0.1f);
		std::vector<float> noise(static_cast<size_t>(fs));
		for (float &v : noise)
			v = nd(rng);
		double share = 1.0;
		median_f0(noise, fs, 0.1, &share);
		check(share < 0.05, "White noise is unvoiced (voiced share)", share);
		std::vector<float> silence(static_cast<size_t>(fs), 0.0f);
		median_f0(silence, fs, 0.1, &share);
		check(share == 0.0, "Silence is unvoiced", share);
	}

	std::puts("-- TD-PSOLA");
	{
		const double f0 = 110.0; // dense harmonics, so LPC sees the formants and not one harmonic
		const auto v = synth_vowel(fs, f0, f0, 2.0);
		for (float st : {-1.0f, -2.5f, -4.0f}) {
			const float ratio = std::exp2(st / 12.0f);
			const auto y = run_shifter(v, fs, ratio);
			const double got = median_f0(y, fs, 0.3);
			char label[96];
			std::snprintf(label, sizeof label, "%.1f st: output F0 within 1 %% of %.1f Hz", st, f0 * ratio);
			check(std::fabs(got / (f0 * ratio) - 1.0) < 0.01, label, got);

			// Formants stay put (plain resampling would move them by the ratio)
			const double f1_in = formant_peak(v, fs, size_t(fs * 0.5), size_t(fs), 450, 1000);
			const double f1_out = formant_peak(y, fs, size_t(fs * 0.5), size_t(fs), 450, 1000);
			const double f2_in = formant_peak(v, fs, size_t(fs * 0.5), size_t(fs), 1000, 1600);
			const double f2_out = formant_peak(y, fs, size_t(fs * 0.5), size_t(fs), 1000, 1600);
			std::snprintf(label, sizeof label, "%.1f st: F1 %.0f -> %.0f Hz, within 4 %% (resampling %.2f)",
				      st, f1_in, f1_out, ratio);
			check(std::fabs(f1_out / f1_in - 1) < 0.04, label, f1_out / f1_in);
			std::snprintf(label, sizeof label, "%.1f st: F2 %.0f -> %.0f Hz, within 4 %%", st, f2_in,
				      f2_out);
			check(std::fabs(f2_out / f2_in - 1) < 0.04, label, f2_out / f2_in);

			// Loudness stays close (fewer pulses per second at a lower pitch)
			double e_in = 0, e_out = 0;
			for (size_t i = size_t(fs * 0.5); i < size_t(fs * 1.5); ++i) {
				e_in += double(v[i]) * v[i];
				e_out += double(y[i]) * y[i];
			}
			std::snprintf(label, sizeof label, "%.1f st: level within 2 dB", st);
			check(std::fabs(10 * std::log10(e_out / e_in)) < 2.0, label, 10 * std::log10(e_out / e_in));
		}

		// Gliding voice 100 -> 180 Hz at -2 st follows the glide
		const auto glide = synth_vowel(fs, 100.0, 180.0, 2.0);
		const auto yg = run_shifter(glide, fs, std::exp2(-2.0f / 12.0f));
		const double mid_in =
			median_f0(std::vector<float>(glide.begin() + 40000, glide.begin() + 56000), fs, 0.0);
		const double mid_out = median_f0(std::vector<float>(yg.begin() + 40000, yg.begin() + 56000), fs, 0.0);
		check(std::fabs(mid_out / mid_in - std::exp2(-2.0 / 12.0)) < 0.02, "Glide 100->180 Hz: -2 st tracked",
		      mid_out / mid_in);

		// Low voice gliding down 130 -> 85 Hz (the slow side of the tracker) at -2 st
		const auto down = synth_vowel(fs, 130.0, 85.0, 2.0);
		const auto yd = run_shifter(down, fs, std::exp2(-2.0f / 12.0f));
		const double din = median_f0(std::vector<float>(down.begin() + 40000, down.begin() + 56000), fs, 0.0);
		const double dout = median_f0(std::vector<float>(yd.begin() + 40000, yd.begin() + 56000), fs, 0.0);
		check(std::fabs(12 * std::log2(dout / din) + 2.0) < 0.15, "Glide 130->85 Hz: -2 st within 0.15 st",
		      12 * std::log2(dout / din));
		const auto steady90 = synth_vowel(fs, 90.0, 90.0, 2.0);
		const auto y90 = run_shifter(steady90, fs, std::exp2(-4.0f / 12.0f));
		check(std::fabs(12 * std::log2(median_f0(y90, fs, 0.3) / 90.0) + 4.0) < 0.05,
		      "Steady 90 Hz at -4 st within 0.05 st", 12 * std::log2(median_f0(y90, fs, 0.3) / 90.0));

		// Unvoiced input passes untouched, with the same latency
		std::mt19937 rng(5);
		std::normal_distribution<float> nd(0.0f, 0.1f);
		std::vector<float> noise(static_cast<size_t>(fs));
		for (float &x : noise)
			x = nd(rng);
		int lat = 0;
		const auto yn = run_shifter(noise, fs, std::exp2(-4.0f / 12.0f), &lat);
		double err = 0, ref = 0;
		for (size_t i = size_t(fs * 0.2); i < noise.size(); ++i) {
			const double d = yn[i] - noise[i - size_t(lat)];
			err += d * d;
			ref += double(noise[i - size_t(lat)]) * noise[i - size_t(lat)];
		}
		check(10 * std::log10(err / ref + 1e-30) < -40.0,
		      "Noise: output = input delayed by the latency (err dB)", 10 * std::log10(err / ref + 1e-30));

		// Ratio 1: a voiced signal comes out as the dry, delayed one
		const auto y1 = run_shifter(v, fs, 1.0f, &lat);
		err = ref = 0;
		for (size_t i = size_t(fs * 0.2); i < v.size(); ++i) {
			const double d = y1[i] - v[i - size_t(lat)];
			err += d * d;
			ref += double(v[i - size_t(lat)]) * v[i - size_t(lat)];
		}
		check(10 * std::log10(err / ref + 1e-30) < -60.0, "Ratio 1: transparent (err dB)",
		      10 * std::log10(err / ref + 1e-30));
	}

	std::puts("-- Resonance (Hito 4): formants without the pitch");
	{
		check(std::fabs(snp::resonance_to_formant(0.0f) - 1.0f) < 1e-6, "Resonance 0 % -> formants kept",
		      snp::resonance_to_formant(0.0f));
		check(std::fabs(snp::resonance_to_formant(1.0f) - 0.85f) < 1e-6, "Resonance 100 % -> formants -15 %",
		      snp::resonance_to_formant(1.0f));

		const double f0 = 110.0;
		const auto v = synth_vowel(fs, f0, f0, 2.0);
		const size_t from = size_t(fs * 0.5), len = size_t(fs);
		const double f1_in = formant_peak(v, fs, from, len, 400, 900);
		const double f2_in = formant_peak(v, fs, from, len, 900, 1500);
		for (float st : {0.0f, -2.5f}) {
			for (float k : {0.925f, 0.85f}) {
				const float ratio = std::exp2(st / 12.0f);
				const auto y = run_shifter(v, fs, ratio, nullptr, k);
				const double got = median_f0(y, fs, 0.3);
				char label[112];
				std::snprintf(label, sizeof label, "%.1f st, formants x%.3f: F0 within 1 %% of %.1f Hz",
					      st, k, f0 * ratio);
				check(std::fabs(got / (f0 * ratio) - 1.0) < 0.01, label, got);
				const double f1 = formant_peak(y, fs, from, len, 400, 900) / f1_in;
				const double f2 = formant_peak(y, fs, from, len, 900, 1500) / f2_in;
				std::snprintf(label, sizeof label,
					      "%.1f st, formants x%.3f: F1 x%.3f, F2 x%.3f (within 3 %%)", st, k, f1,
					      f2);
				check(std::fabs(f1 / k - 1) < 0.03 && std::fabs(f2 / k - 1) < 0.03, label, f1);
				double e_in = 0, e_out = 0;
				for (size_t i = from; i < from + len; ++i) {
					e_in += double(v[i]) * v[i];
					e_out += double(y[i]) * y[i];
				}
				std::snprintf(label, sizeof label, "%.1f st, formants x%.3f: level within 2 dB", st, k);
				check(std::fabs(10 * std::log10(e_out / e_in)) < 2.0, label,
				      10 * std::log10(e_out / e_in));
			}
		}

		// Unvoiced input keeps its spectrum: the formant factor only touches voiced grains
		std::mt19937 rng(9);
		std::normal_distribution<float> nd(0.0f, 0.1f);
		std::vector<float> noise(static_cast<size_t>(fs));
		for (float &x : noise)
			x = nd(rng);
		int lat = 0;
		const auto yn = run_shifter(noise, fs, 1.0f, &lat, 0.85f);
		double err = 0, ref = 0;
		for (size_t i = size_t(fs * 0.2); i < noise.size(); ++i) {
			const double d = yn[i] - noise[i - size_t(lat)];
			err += d * d;
			ref += double(noise[i - size_t(lat)]) * noise[i - size_t(lat)];
		}
		check(10 * std::log10(err / ref + 1e-30) < -40.0, "Noise with formants x0.85: untouched (err dB)",
		      10 * std::log10(err / ref + 1e-30));
	}

	std::puts("-- Creative mode (Hito 4): Signalsmith Stretch to -12 st");
	{
		const double rate = 48000.0;
		snp::VoiceEngine probe;
		probe.prepare(rate);
		const double lat = probe.latency_ms(1);
		check(lat > 60.0 && lat < 140.0, "Creative latency reported, 60-140 ms", lat);
		check(probe.latency_ms(0) < 25.0, "Natural (PSOLA) latency unchanged, < 25 ms",
		      probe.latency_ms(false));

		const double f0 = 180.0; // -12 st lands at 90 Hz, inside the test detector's range
		const auto v = synth_vowel(rate, f0, f0, 2.5);
		for (float depth : {0.70f, 1.0f}) {
			snp::VoiceParams p;
			p.creative = true;
			p.depth = depth;
			p.resonance = 0.0f;
			const auto y = run_engine(v, rate, p);
			const double want = snp::pitch_st(p);
			const double got = 12.0 * std::log2(median_f0(y, rate, 0.6) / f0);
			char label[96];
			std::snprintf(label, sizeof label, "Depth %.0f %%: %.1f st within 0.15 st", depth * 100, want);
			check(std::fabs(got - want) < 0.15, label, got);
		}

		// Formants at -12 st: kept near the input's (the library estimates the envelope from the harmonics, so
		// a 180 Hz voice gives it a coarse one), and Resonance moves them by its factor relative to that
		const size_t from = size_t(rate * 0.8), len = size_t(rate);
		double f1_res[2] = {}, f2_res[2] = {};
		for (int r = 0; r < 2; ++r) {
			snp::VoiceParams p;
			p.creative = true;
			p.depth = 1.0f;
			p.resonance = float(r);
			p.bypass_eq = p.bypass_saturation = true; // the envelope alone
			const auto y = run_engine(v, rate, p);
			f1_res[r] = formant_peak(y, rate, from, len, 450, 900);
			f2_res[r] = formant_peak(y, rate, from, len, 900, 1500);
		}
		char flabel[128];
		std::snprintf(flabel, sizeof flabel, "-12 st: F1 %.0f Hz, F2 %.0f Hz (vowel 700 / 1200, within 12 %%)",
			      f1_res[0], f2_res[0]);
		check(std::fabs(f1_res[0] / 700 - 1) < 0.12 && std::fabs(f2_res[0] / 1200 - 1) < 0.12, flabel,
		      f2_res[0] / 1200);
		const double k1 = f1_res[1] / f1_res[0], k2 = f2_res[1] / f2_res[0];
		std::snprintf(flabel, sizeof flabel, "-12 st, Resonance 100 %%: F1 x%.3f, F2 x%.3f (want x0.85, 6 %%)",
			      k1, k2);
		check(std::fabs(k1 / 0.85 - 1) < 0.06 && std::fabs(k2 / 0.85 - 1) < 0.06, flabel, k1);

		// Switching engines live: a short fade, no clicks, no NaN
		std::vector<float> tone(size_t(rate * 2.0));
		for (size_t i = 0; i < tone.size(); ++i)
			tone[i] = float(0.25 * std::sin(2 * std::numbers::pi * 200.0 * double(i) / rate));
		snp::VoiceEngine e;
		snp::VoiceParams p;
		e.set_params(p);
		e.prepare(rate);
		double worst = 0;
		bool finite = true;
		float prev = 0;
		for (size_t i = 0; i < tone.size(); ++i) {
			if (i % size_t(rate * 0.25) == 0) {
				p.creative = !p.creative;
				e.set_params(p);
			}
			const float y = e.process(tone[i]);
			finite &= std::isfinite(y);
			if (i > size_t(rate * 0.2))
				worst = std::max(worst, double(std::fabs(y - prev)));
			prev = y;
		}
		// Wider windows: the latency grows with the window, and switching windows live is as clean
		for (int w = 1; w < snp::kCreativeWindows; ++w) {
			char wl[96];
			std::snprintf(wl, sizeof wl, "Creative %.0f ms window: latency over the 80 ms one",
				      snp::kCreativeWindowMs[w]);
			check(probe.latency_ms(1 + w) > probe.latency_ms(w) + 20.0, wl, probe.latency_ms(1 + w));
		}
		{
			snp::VoiceParams pw;
			pw.creative = true;
			pw.creative_window = 2;
			pw.depth = 1.0f;
			const auto yw = run_engine(v, rate, pw);
			const double got = 12.0 * std::log2(median_f0(yw, rate, 0.6) / f0);
			check(std::fabs(got + 12.0) < 0.15, "160 ms window: -12 st within 0.15 st", got);
		}
		snp::VoiceEngine ew;
		snp::VoiceParams pw;
		pw.creative = true;
		ew.set_params(pw);
		ew.prepare(rate);
		double worst_w = 0;
		bool finite_w = true;
		float prev_w = 0;
		for (size_t i = 0; i < tone.size(); ++i) {
			if (i % size_t(rate * 0.25) == 0) {
				pw.creative_window = (pw.creative_window + 1) % snp::kCreativeWindows;
				ew.set_params(pw);
			}
			const float y = ew.process(tone[i]);
			finite_w &= std::isfinite(y);
			if (i > size_t(rate * 0.3))
				worst_w = std::max(worst_w, double(std::fabs(y - prev_w)));
			prev_w = y;
		}
		check(finite_w, "Switching Creative windows 8 times: always finite", finite_w ? 1 : 0);
		check(worst_w < 0.03, "Switching Creative windows: largest sample step (no clicks)", worst_w);
		check(finite, "Switching engines 8 times: always finite", finite ? 1 : 0);
		// A 0.25 sine at 200 Hz moves at most 0.0065 per sample; the fades keep the switches near that
		check(worst < 0.03, "Switching engines: largest sample step (no clicks)", worst);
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
		q.bypass_pitch = q.bypass_saturation = q.bypass_compressor = q.bypass_limiter = true;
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

	std::puts("-- Editor: LPC formant graph (milestone 4)");
	{
		snp::FormantAnalyzer fa;
		const struct {
			double f0, f1, f2, f3;
		} vowels[] = {{120, 700, 1200, 2600}, {210, 300, 2200, 3000}, {100, 500, 1500, 2500}};
		for (const auto &v : vowels) {
			for (double rate : {44100.0, 48000.0}) {
				const auto x = synth_vowel(rate, v.f0, v.f0, 0.5, v.f1, v.f2, v.f3);
				const int n = snp::FormantAnalyzer::window_samples(rate);
				const auto fr = fa.analyze(x.data() + x.size() - size_t(n), n, rate);
				const double want[3] = {v.f1, v.f2, v.f3};
				// LPC leans toward the nearest harmonic when F1 sits under 2 x F0 (high voice, closed vowel):
				// a known limit of the method, so F1 gets 25 % there and 8 % elsewhere
				const double tol1 = v.f1 < 2.0 * v.f0 ? 0.25 : 0.08;
				double worst = std::fabs(fr.formant_hz[0] / want[0] - 1.0) * (0.08 / tol1);
				for (int k = 1; k < 3; ++k)
					worst = std::max(worst, std::fabs(fr.formant_hz[size_t(k)] / want[k] - 1.0));
				char label[128];
				std::snprintf(
					label, sizeof label,
					"%.1f kHz, F0 %.0f: F1-F3 %.0f / %.0f / %.0f Hz (want %.0f / %.0f / %.0f)",
					rate / 1000, v.f0, fr.formant_hz[0], fr.formant_hz[1], fr.formant_hz[2], v.f1,
					v.f2, v.f3);
				check(fr.valid && worst < 0.08, label, worst);
			}
		}
		// Resonance shows up in the graph: the engine's output formants move down by its factor
		const double rate = 48000.0;
		const auto x = synth_vowel(rate, 120, 120, 1.0);
		snp::VoiceParams p;
		p.depth = 0.0f;
		p.resonance = 1.0f;
		p.bypass_eq = p.bypass_saturation = true;
		const auto y = run_engine(x, rate, p);
		const int n = snp::FormantAnalyzer::window_samples(rate);
		const auto fi = fa.analyze(x.data() + x.size() - size_t(n), n, rate);
		const auto fo = fa.analyze(y.data() + y.size() - size_t(n), n, rate);
		const double k1 = fo.formant_hz[0] / fi.formant_hz[0], k2 = fo.formant_hz[1] / fi.formant_hz[1];
		char label[96];
		std::snprintf(label, sizeof label,
			      "Resonance 100 %% in the graph: F1 x%.3f, F2 x%.3f (want x0.85, 6 %%)", k1, k2);
		check(std::fabs(k1 / 0.85 - 1) < 0.06 && std::fabs(k2 / 0.85 - 1) < 0.06, label, k1);
		// Silence: nothing to show, no NaN
		std::vector<float> zeros(size_t(n), 0.0f);
		check(!fa.analyze(zeros.data(), n, rate).valid, "Silence: no formants", 0);

		snp::SampleTap tap;
		for (int i = 0; i < 10000; ++i)
			tap.push(float(i), float(-i));
		float ti[4], to[4];
		const uint32_t got = tap.copy_latest(ti, to, 4);
		check(got == 4 && ti[0] == 9996.0f && ti[3] == 9999.0f && to[3] == -9999.0f,
		      "Sample tap: newest samples in order", ti[3]);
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

	std::puts("\n-- Voice awareness (Hito 3) --");
	for (double rate : {44100.0, 48000.0}) {
		using snp::Sound;
		char label[96];
		const auto vowel = synth_vowel(rate, 120.0, 120.0, 0.5);

		// Vowel, sibilant, vowel
		const auto sib = band_noise(rate, 0.4, 4000.0, 9000.0, 0.05, 1);
		auto cls = classify_all(concat({vowel, sib, vowel}), rate);
		std::snprintf(label, sizeof label, "%.1f kHz: vowel classified as vowel", rate / 1000);
		const double v_share = share(cls, rate, 0.1, 0.48, {Sound::Vowel});
		check(v_share > 0.95, label, v_share);
		std::snprintf(label, sizeof label, "%.1f kHz: sibilant classified as fricative", rate / 1000);
		const double s_share = share(cls, rate, 0.52, 0.88, {Sound::Fricative, Sound::Plosive});
		check(s_share > 0.95, label, s_share);
		std::snprintf(label, sizeof label, "%.1f kHz: vowel after the sibilant is a vowel again", rate / 1000);
		const double v2_share = share(cls, rate, 0.92, 1.38, {Sound::Vowel});
		check(v2_share > 0.95, label, v2_share);

		// Silence and a very low noise floor
		cls = classify_all(concat({vowel, std::vector<float>(size_t(rate * 0.3), 0.0f),
					   band_noise(rate, 0.3, 100.0, 10000.0, 0.0001, 2)}),
				   rate);
		std::snprintf(label, sizeof label, "%.1f kHz: silence and -80 dB noise are silence", rate / 1000);
		const double sil = share(cls, rate, 0.55, 1.1, {Sound::Silence});
		check(sil > 0.98, label, sil);

		// Breath: quiet mid-band noise, ~28 dB under the voice
		cls = classify_all(concat({vowel, band_noise(rate, 0.5, 400.0, 3000.0, 0.0028, 3)}), rate);
		std::snprintf(label, sizeof label, "%.1f kHz: quiet mid-band noise is breath", rate / 1000);
		const double br = share(cls, rate, 0.55, 0.98, {Sound::Breath});
		check(br > 0.9, label, br);

		// Plosive: a 10 ms broadband burst after a pause, then the vowel
		auto burst = band_noise(rate, 0.010, 500.0, 10000.0, 0.08, 4);
		cls = classify_all(concat({vowel, std::vector<float>(size_t(rate * 0.08), 0.0f), burst, vowel}), rate);
		std::snprintf(label, sizeof label, "%.1f kHz: burst after a pause is a plosive", rate / 1000);
		const double pl = share(cls, rate, 0.58, 0.60, {Sound::Plosive});
		check(pl > 0.5, label, pl);

		// Nasal murmur: one strong low resonance, ~10 dB under the vowels
		auto nasal = synth_vowel(rate, 120.0, 120.0, 0.4, 250.0, 2200.0, 3300.0);
		for (float &v : nasal)
			v *= 0.3f;
		cls = classify_all(concat({vowel, nasal}), rate);
		std::snprintf(label, sizeof label, "%.1f kHz: nasal murmur is nasal", rate / 1000);
		const double na = share(cls, rate, 0.55, 0.88, {Sound::Nasal});
		check(na > 0.8, label, na);
	}

	{
		// Phantom pitch: a sibilant over a faint hum. YIN only listens below 1.2 kHz and calls it voiced;
		// without awareness PSOLA would chop the hiss into pitch-period grains (a buzz).
		const double rate = 48000.0;
		const auto vowel = synth_vowel(rate, 120.0, 120.0, 0.5);
		auto sib = band_noise(rate, 0.6, 4000.0, 9000.0, 0.06, 5);
		for (size_t i = 0; i < sib.size(); ++i)
			sib[i] += float(0.01 * std::sin(2 * std::numbers::pi * 110.0 * double(i) / rate));
		const auto x = concat({vowel, sib});
		double voiced = 0;
		median_f0(std::vector<float>(sib.begin(), sib.end()), rate, 0.05, &voiced);
		check(voiced > 0.5, "Phantom-pitch case: YIN calls the hissy hum voiced", voiced);

		snp::VoiceParams p;
		p.depth = 1.0f;
		p.naturalness = 1.0f;
		snp::VoiceParams ref = p;
		ref.bypass_pitch = true;
		const auto y_ref = run_engine(x, rate, ref);
		const auto y = run_engine(x, rate, p);
		p.bypass_awareness = true;
		const auto y_off = run_engine(x, rate, p);
		ref.bypass_awareness = true;
		const auto y_off_ref = run_engine(x, rate, ref);
		auto err_db = [&](const std::vector<float> &a, const std::vector<float> &b) {
			const size_t from = size_t(rate * 0.56) + 1000, to = x.size();
			std::vector<float> d(a.size());
			for (size_t i = 0; i < a.size(); ++i)
				d[i] = a[i] - b[i];
			return db(rms_range(d, from, to) / rms_range(b, from, to));
		};
		const double on = err_db(y, y_ref), off = err_db(y_off, y_off_ref);
		check(off > -20.0, "Without awareness the sibilant gets shifted (buzz)", off);
		check(on < -40.0, "With awareness the sibilant passes unshifted", on);

		// Vowels are still shifted through the whole engine
		snp::VoiceParams v;
		v.depth = 0.7f;
		const auto yv = run_engine(synth_vowel(rate, 110.0, 110.0, 1.0), rate, v);
		const double f_out = median_f0(yv, rate, 0.3);
		const double st = 12.0 * std::log2(f_out / 110.0);
		check(std::fabs(st + 2.5) < 0.1, "Engine at depth 70 %: vowel shifted -2.5 st", st);
	}

	{
		// Breath reduction and silence gate: the requested dB, only where they apply
		const double rate = 48000.0;
		const auto vowel = synth_vowel(rate, 120.0, 120.0, 0.6);
		const auto x = concat({vowel, band_noise(rate, 0.6, 400.0, 3000.0, 0.0028, 6), vowel,
				       band_noise(rate, 0.6, 100.0, 10000.0, 0.0002, 7)});
		snp::VoiceParams p;
		p.bypass_compressor = true; // the comparison is level against level
		const auto y0 = run_engine(x, rate, p);
		p.breath_reduction_db = 12.0f;
		p.silence_gate_db = 20.0f;
		const auto y1 = run_engine(x, rate, p);
		auto ratio_db = [&](double a, double b) {
			const size_t from = size_t(rate * a), to = size_t(rate * b);
			return db(rms_range(y1, from, to) / rms_range(y0, from, to));
		};
		const double breath = ratio_db(0.7, 1.15), gate = ratio_db(1.9, 2.35), voice = ratio_db(1.3, 1.75);
		check(breath < -9.0 && breath > -14.0, "Breath reduction 12 dB", breath);
		check(gate < -16.0 && gate > -22.0, "Silence gate 20 dB", gate);
		check(std::fabs(voice) < 0.3, "Voice untouched by breath reduction and gate", voice);
	}

	std::printf("\n%s (%d failure%s)\n", failures ? "FAILED" : "ALL PASSED", failures, failures == 1 ? "" : "s");
	return failures ? 1 : 0;
}
